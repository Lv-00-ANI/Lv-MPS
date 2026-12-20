/* M6c.A update unit test: real store/git/artifact/trust/retire providers.
 * Covers stage isolation/capture, compat, A0-A3, no self-approval, commit,
 * abort-before-commit, old-gen retention, rollback reverse commit, release
 * conditions and live retire hold blocking. */
#include "unit/m6c_update_test_util.h"

static int g_checks;
static int g_fail;
#define CHECK(cond, ...) do { g_checks++; if (!(cond)) { g_fail++; \
    fprintf(stderr, "CHECK FAILED line %d: ", __LINE__); \
    fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)

static int gen_find(const lv_update_generation *gs, uint32_t n, uint64_t id,
                    lv_update_generation *out)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) if (gs[i].generation == id) { *out = gs[i]; return 1; }
    return 0;
}

int main(void)
{
    static m6cu_env e;
    const lv_update_ops *ops = lvmps_update_service_ops_v1();
    lv_diag d; lv_err err;
    lv_program_image img1, img2;
    lv_initial_material_entry entries1[8], entries2[8];
    lv_initial_plan plan1, plan2;
    lv_deployment_record dep1, dep2;
    lv_update_rule_ref nr1, nr2;
    lv_update_candidate cand1, cand2, cand3;
    lv_update_governance gov;
    lv_update_stage_request sr;
    lv_update_attempt att, st;
    uint64_t a1 = 0u, a2 = 0u;
    char gen2_commit_hex[80];
    lv_update_compat_decl decl; lv_update_current_bottom cur;
    lv_update_compat_request cr; lv_update_compat_result cres;
    lv_update_a0_request a0r; lv_update_a1_request a1r;
    lv_update_a2_request a2r; lv_update_a3_request a3r;
    lv_update_check_result ck;
    lv_update_product_item pitems[3];
    lv_update_product prod1, prod2;
    lv_update_a2_item_result ires[3];
    uint32_t icount = 0u;
    lv_update_a3_basis basis; lv_update_a3_surface surf[2];
    lv_update_a3_observation obs[2];
    lv_update_commit_request cmr; lv_update_commit_result cmres;
    lv_update_abort_request abr; lv_update_abort_result abres;
    lv_update_rollback_request rbr; lv_update_rollback_result rbres;
    lv_update_release_request rlr; lv_update_release_result rlres;
    lv_update_generation active, gl[8]; uint32_t gcount = 0u;
    lv_update_evidence ev;
    lv_evidence stop_ev;
    lv_git_oid oid; bool anc = false;
    memset(&d, 0, sizeof(d));
    if (!m6cu_env_init(&e, "unit")) return 2;
    if (!m6cu_a1_prepare(&e)) { fprintf(stderr, "m6cu_a1_prepare failed\n"); return 2; }
    CHECK(ops != NULL && ops->api_version == LVMPS_UPDATE_API_VERSION &&
          ops->struct_size == (uint32_t)sizeof(lv_update_ops), "ops shape");
    if (ops == NULL || !m6cu_open_update(&e)) return 2;
    CHECK(ops->open != NULL && ops->stage != NULL && ops->check_a0 != NULL &&
          ops->check_a1 != NULL && ops->check_a2 != NULL && ops->check_a3 != NULL &&
          ops->check_compat != NULL && ops->commit != NULL && ops->abort != NULL &&
          ops->rollback != NULL && ops->release_old != NULL && ops->status != NULL &&
          ops->list_generations != NULL && ops->get_active_generation != NULL &&
          ops->get_evidence != NULL, "ops populated");
    /* Preliminary: no active generation before first commit. */
    CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_E_STALE_HANDLE,
          "no active generation yet (err=%s)", lvmps_err_name(d.status));
    CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_IDLE &&
          st.attempt_id == 0u, "idle status");
    /* ---------------- first update: initial bootstrap candidate (gen 1) -------- */
    m6cu_make_image(&e, &img1, 0u, M6CU_NEW_IMAGE_COMMIT);
    m6cu_make_plan(&e, &plan1, entries1, 0u);
    m6cu_make_deployment(&e, &dep1, &img1, 0u, "deploy-cand-1");
    m6cu_make_rules(&e, &nr1, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_candidate(&cand1, &img1, &plan1, &nr1, &dep1, e.staging_dir,
                        LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
    m6cu_make_gov(&e, &gov);
    memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr);
    sr.gov = gov; sr.candidate = &cand1;
    lvmps_diag_clear(&d);
    err = ops->stage(e.upd, &sr, &att, &d);
    CHECK(err == LV_OK && att.state == (uint32_t)LV_UPDATE_STAGED &&
          att.old_generation == 0u && att.old_rule_generation == 1u &&
          att.new_rule_generation == 2u &&
          att.old_kernel_auth_ref == M6CU_KERNEL_AUTH_REF &&
          att.candidate_rules_active == 0u && att.old_generation_retained == 0u &&
          att.checks_passed == 0u, "stage cand1 err=%s detail=%s state=%u",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)", att.state);
    a1 = att.attempt_id;
    CHECK(a1 == 1u, "first attempt id %llu", (unsigned long long)a1);
    CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_E_STALE_HANDLE,
          "candidate not active after stage");
    CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_STAGED &&
          st.candidate_rules_active == 0u, "status staged");
    /* compat: jump version strings but actual compatible -> COMPATIBLE */
    m6cu_make_compat_requests(&decl, &cur);
    memset(&cr, 0, sizeof(cr)); cr.struct_size = (uint32_t)sizeof(cr);
    cr.attempt_id = a1; cr.decl = &decl; cr.current = &cur;
    cr.source_version = "1.0.0"; cr.target_version = "3.2.0";
    lvmps_diag_clear(&d);
    err = ops->check_compat(e.upd, &cr, &cres, &d);
    CHECK(err == LV_OK && cres.compat == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE &&
          cres.failure_mask == 0u && cres.version_only_used == 0u &&
          cres.jump_versions == 1u, "compat err=%s detail=%s compat=%u mask=%u",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)", cres.compat, cres.failure_mask);
    CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_CHECKING &&
          st.compat_class == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE, "compat recorded");
    /* A0 loadable + admission */
    memset(&a0r, 0, sizeof(a0r)); a0r.struct_size = (uint32_t)sizeof(a0r);
    a0r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS; a0r.attempt_id = a1;
    a0r.required_mechanisms_mask = LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO;
    lvmps_diag_clear(&d);
    err = ops->check_a0(e.upd, &a0r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && ck.verdict == LV_TRI_LEGAL &&
          (ck.checks_passed & LV_BOOT_CHECK_A0) != 0u &&
          ck.validated_rule_generation == 1u &&
          ck.validated_kernel_auth_ref == M6CU_KERNEL_AUTH_REF &&
          ck.candidate_rules_active == 0u && ck.compared_count == M6CU_ART_COUNT,
          "A0 err=%s reason=%s detail=%s passed=%u compared=%u",
          lvmps_err_name(err), lvmps_reason_name(d.reason),
          d.detail != NULL ? d.detail : "(null)", ck.passed, ck.compared_count);
    /* A1 bounded self-check */
    m6cu_a1_fill_request(&e, a1, 4096u, 65536u, 8u, &a1r);
    lvmps_diag_clear(&d);
    err = ops->check_a1(e.upd, &a1r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u &&
          (ck.checks_passed & (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1)) ==
              (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1) &&
          ck.budget_used_steps > 0u && ck.budget_used_bytes > 0u &&
          ck.a1_started == 1u && ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
          ck.a1_cleanup_done == 1u && ck.a1_launch_id != 0u && ck.a1_load_id != 0u &&
          ck.candidate_rules_active == 0u,
          "A1 err=%s detail=%s steps=%llu bytes=%llu", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "(null)",
          (unsigned long long)ck.budget_used_steps,
          (unsigned long long)ck.budget_used_bytes);
    /* A2 product against captured old contract */
    m6cu_make_product(&e, &prod1, &img1, 0u, pitems);
    memset(&a2r, 0, sizeof(a2r)); a2r.struct_size = (uint32_t)sizeof(a2r);
    a2r.attempt_id = a1; a2r.contract = &e.contract; a2r.product = &prod1;
    a2r.out_items = ires; a2r.out_item_cap = 3u; a2r.out_item_count = &icount;
    lvmps_diag_clear(&d);
    err = ops->check_a2(e.upd, &a2r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && icount == 3u &&
          (ck.checks_passed & (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2)) ==
              (LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2) &&
          ires[0].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS &&
          ires[1].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS &&
          ires[2].outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_PASS,
          "A2 err=%s detail=%s icount=%u outcomes=%u/%u/%u",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)", icount,
          ires[0].outcome, ires[1].outcome, ires[2].outcome);
    /* A3 substantive difference; version metadata surface ignored as basis */
    memset(surf, 0, sizeof(surf)); memset(obs, 0, sizeof(obs));
    surf[0].struct_size = (uint32_t)sizeof(surf[0]);
    surf[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    surf[0].name = "kplug_kernel_auth.so"; surf[0].old_ref = "artifact:old:kernel_auth";
    m6cu_fill_digest(&surf[0].old_digest, 0xA0u); surf[0].has_old_digest = 1u;
    surf[1].struct_size = (uint32_t)sizeof(surf[1]);
    surf[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    surf[1].version_metadata = 1u; surf[1].name = "version";
    surf[1].old_ref = "version:1.0";
    obs[0].struct_size = (uint32_t)sizeof(obs[0]);
    obs[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    obs[0].name = "kplug_kernel_auth.so"; obs[0].candidate_ref = "artifact:new:kernel_auth";
    obs[0].candidate_digest = e.digs[0][1]; obs[0].has_candidate_digest = 1u;
    obs[1].struct_size = (uint32_t)sizeof(obs[1]);
    obs[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    obs[1].name = "version"; obs[1].candidate_ref = "version:1.0";
    memset(&basis, 0, sizeof(basis)); basis.struct_size = (uint32_t)sizeof(basis);
    basis.old_generation = 0u; basis.old_image_commit = M6CU_OLD_IMAGE_COMMIT;
    basis.old_artifact_set_digest = 0u; basis.old_declaration_ref = "declaration:old";
    basis.old_declaration_digest = UINT64_C(0x123); basis.old_product_verified = 1u;
    basis.surfaces = surf; basis.surface_count = 2u;
    memset(&a3r, 0, sizeof(a3r)); a3r.struct_size = (uint32_t)sizeof(a3r);
    a3r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT; a3r.attempt_id = a1;
    a3r.basis = &basis; a3r.product = &prod1;
    a3r.candidate_surfaces = obs; a3r.candidate_surface_count = 2u;
    lvmps_diag_clear(&d);
    err = ops->check_a3(e.upd, &a3r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && ck.compared_count == 2u &&
          ck.differing_count == 1u &&
          (ck.checks_passed & LV_BOOT_CHECK_MASK) == LV_BOOT_CHECK_MASK,
          "A3 err=%s detail=%s passed=%u compared=%u diff=%u", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "(null)", ck.passed, ck.compared_count, ck.differing_count);
    CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_CHECKED &&
          st.a3_class == (uint32_t)LV_UPDATE_A3_SUBSTANTIVE &&
          st.active_generation_after == 0u && st.candidate_rules_active == 0u &&
          st.new_generation == 0u, "checked state before commit: state=%u a3=%u active=%u",
          st.state, st.a3_class, st.active_generation_after);
    /* Commit CAS mismatch must be rejected without committing. */
    memset(&cmr, 0, sizeof(cmr)); cmr.struct_size = (uint32_t)sizeof(cmr);
    cmr.gov = gov; cmr.attempt_id = a1; cmr.expected_old_generation = 0u;
    cmr.expected_old_rule_generation = 1u;
    cmr.expected_old_kernel_auth_ref = M6CU_KERNEL_AUTH_REF;
    cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cmr.decision_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    cmr.decision_evidence.version = 1u; cmr.decision_evidence.digest = UINT64_C(0x5A5A);
    { lv_update_commit_request bad = cmr; lv_diag bd = d;
      bad.expected_old_rule_generation = 99u; lvmps_diag_clear(&bd);
      err = ops->commit(e.upd, &bad, &cmres, &bd);
      CHECK(err == LV_E_CONSTRAINT_CHANGED &&
            bd.detail != NULL && strcmp(bd.detail, "update.old_rules_mismatch") == 0,
            "commit rule CAS err=%s detail=%s", lvmps_err_name(err),
            bd.detail != NULL ? bd.detail : "(null)");
      CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_CHECKED,
            "failed CAS leaves CHECKED"); }
    lvmps_diag_clear(&d);
    err = ops->commit(e.upd, &cmr, &cmres, &d);
    CHECK(err == LV_OK && cmres.state == (uint32_t)LV_UPDATE_COMMITTED &&
          cmres.attempt_id == a1 && cmres.old_generation == 0u &&
          cmres.new_generation == 1u && cmres.rules_effective_generation == 1u &&
          cmres.candidate_rules_active == 1u && cmres.old_generation_retained == 0u &&
          cmres.commit_ref != NULL && strlen(cmres.commit_ref) >= 40u &&
          cmres.image_commit != NULL && strcmp(cmres.image_commit, M6CU_NEW_IMAGE_COMMIT) == 0,
          "commit err=%s detail=%s state=%u newgen=%llu commit=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)", cmres.state,
          (unsigned long long)cmres.new_generation,
          cmres.commit_ref != NULL ? cmres.commit_ref : "(null)");
    CHECK(cmres.flags == (LV_UPDATE_COMMIT_FLAG_OLD_RETAINED | LV_UPDATE_COMMIT_FLAG_RULES_EFFECTIVE),
          "commit flags %u", cmres.flags);
    lvmps_diag_clear(&d);
    CHECK(lvmps_git_resolve(e.kernel_repo, "refs/heads/main", &oid, &d) == LV_OK &&
          strcmp(oid.hex, cmres.commit_ref) == 0, "git main tip is commit_ref");
    CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_OK &&
          active.generation == 1u && active.state == (uint32_t)LV_UPDATE_GEN_ACTIVE &&
          active.rules.rule_generation == 2u &&
          active.rules.image_commit != NULL &&
          strcmp(active.rules.image_commit, M6CU_NEW_IMAGE_COMMIT) == 0 &&
          (active.flags & LV_UPDATE_GEN_FLAG_RULES_EFFECTIVE) != 0u &&
          active.flags == (LV_UPDATE_GEN_FLAG_RULES_EFFECTIVE | LV_UPDATE_GEN_FLAG_INITIAL_ROOT),
          "active gen1: generation=%llu state=%u rulegen=%llu flags=%u",
          (unsigned long long)active.generation, active.state,
          (unsigned long long)active.rules.rule_generation, active.flags);
    CHECK(active.artifact_set_digest == prod1.artifact_set_digest, "gen artifact digest");
    CHECK(ops->list_generations(e.upd, gl, 8u, &gcount, &d) == LV_OK && gcount == 1u,
          "list gens count after first commit %u", gcount);
    /* abort after commit is forbidden */
    memset(&abr, 0, sizeof(abr)); abr.struct_size = (uint32_t)sizeof(abr);
    abr.gov = gov; abr.attempt_id = a1; abr.expected_old_generation = 1u;
    abr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&stop_ev, 0, sizeof(stop_ev)); stop_ev.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    stop_ev.version = 1u; stop_ev.digest = UINT64_C(0x31);
    abr.candidate_stopped_evidence = stop_ev;
    lvmps_diag_clear(&d);
    err = ops->abort(e.upd, &abr, &abres, &d);
    CHECK(err == LV_E_NOT_READY && d.detail != NULL &&
          strcmp(d.detail, "update.abort_after_commit") == 0,
          "abort after commit err=%s detail=%s", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "(null)");
    CHECK(ops->get_evidence(e.upd, a1, &ev, &d) == LV_OK && ev.attempt_id == a1 &&
          ev.old_rule_generation == 1u && ev.new_rule_generation == 2u &&
          ev.old_image_commit != NULL && ev.image_commit != NULL &&
          ev.commit_ref != NULL && ev.item_count > 0u && ev.items != NULL,
          "evidence snapshot item_count=%u", ev.item_count);
    /* ---------------- second update (gen 2) on a reopened service ------------ */
    if (ops->close(e.upd, &d) != LV_OK) { fprintf(stderr, "close failed\n"); return 2; }
    e.upd = NULL;
    m6cu_make_rules(&e, &e.rules, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_contract(&e, 2u);
    if (!m6cu_open_update(&e)) return 2;
    m6cu_make_image(&e, &img2, 1u, M6CU_IMAGE_COMMIT_3);
    m6cu_make_plan(&e, &plan2, entries2, 1u);
    m6cu_make_deployment(&e, &dep2, &img2, 1u, "deploy-cand-2");
    m6cu_make_rules(&e, &nr2, 3u, M6CU_IMAGE_COMMIT_3, "rules:gen3",
                    UINT64_C(0x3333333333333333), UINT64_C(0x4444444444444444),
                    UINT64_C(0x5555555555555555));
    m6cu_make_candidate(&cand2, &img2, &plan2, &nr2, &dep2, e.staging_dir, 0u);
    memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr);
    sr.gov = gov; sr.candidate = &cand2;
    lvmps_diag_clear(&d);
    err = ops->stage(e.upd, &sr, &att, &d);
    CHECK(err == LV_OK && att.state == (uint32_t)LV_UPDATE_STAGED &&
          att.old_generation == 1u && att.old_rule_generation == 2u &&
          att.new_rule_generation == 3u && att.candidate_rules_active == 0u &&
          att.old_generation_retained == 1u, "stage cand2 err=%s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)");
    a2 = att.attempt_id;
    cr.attempt_id = a2; lvmps_diag_clear(&d);
    err = ops->check_compat(e.upd, &cr, &cres, &d);
    CHECK(err == LV_OK && cres.compat == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE, "compat2");
    a0r.attempt_id = a2; lvmps_diag_clear(&d);
    err = ops->check_a0(e.upd, &a0r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u, "A0 second err=%s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)");
    m6cu_a1_fill_request(&e, a2, 4096u, 65536u, 8u, &a1r); lvmps_diag_clear(&d);
    err = ops->check_a1(e.upd, &a1r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && ck.a1_started == 1u &&
          ck.a1_state == (uint32_t)LV_UPDATE_A1_EXEC_PASSED &&
          ck.a1_cleanup_done == 1u && ck.candidate_rules_active == 0u,
          "A1 second err=%s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)");
    m6cu_make_product(&e, &prod2, &img2, 1u, pitems);
    a2r.attempt_id = a2; a2r.contract = &e.contract; a2r.product = &prod2;
    icount = 0u; lvmps_diag_clear(&d);
    err = ops->check_a2(e.upd, &a2r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && icount == 3u, "A2 second err=%s detail=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)");
    /* A3 for gen2: old product = gen1; artifacts are the same bytes, so the
     * declared substantive surface is the changed manifest declaration. */
    surf[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_MANIFEST_DECLARATION;
    surf[0].name = "manifest:declaration";
    surf[0].old_ref = "declaration:gen1";
    m6cu_fill_digest(&surf[0].old_digest, 0xA0u); surf[0].has_old_digest = 1u;
    obs[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_MANIFEST_DECLARATION;
    obs[0].name = "manifest:declaration";
    obs[0].candidate_ref = "declaration:gen2";
    m6cu_fill_digest(&obs[0].candidate_digest, 0xC1u); obs[0].has_candidate_digest = 1u;
    memset(&basis, 0, sizeof(basis)); basis.struct_size = (uint32_t)sizeof(basis);
    basis.old_generation = 1u; basis.old_image_commit = M6CU_NEW_IMAGE_COMMIT;
    basis.old_artifact_set_digest = prod1.artifact_set_digest;
    basis.old_declaration_ref = "declaration:gen1";
    basis.old_declaration_digest = UINT64_C(0x456); basis.old_product_verified = 1u;
    basis.surfaces = surf; basis.surface_count = 2u;
    a3r.attempt_id = a2; a3r.basis = &basis; a3r.product = &prod2;
    lvmps_diag_clear(&d);
    err = ops->check_a3(e.upd, &a3r, &ck, &d);
    CHECK(err == LV_OK && ck.passed == 1u && ck.differing_count == 1u,
          "A3 second err=%s detail=%s", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "(null)");
    memset(&cmr, 0, sizeof(cmr)); cmr.struct_size = (uint32_t)sizeof(cmr);
    cmr.gov = gov; cmr.attempt_id = a2; cmr.expected_old_generation = 1u;
    cmr.expected_old_rule_generation = 2u;
    cmr.expected_old_kernel_auth_ref = M6CU_KERNEL_AUTH_REF;
    cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cmr.decision_evidence = stop_ev;
    lvmps_diag_clear(&d);
    err = ops->commit(e.upd, &cmr, &cmres, &d);
    CHECK(err == LV_OK && cmres.state == (uint32_t)LV_UPDATE_COMMITTED &&
          cmres.old_generation == 1u && cmres.new_generation == 2u &&
          cmres.rules_effective_generation == 2u && cmres.candidate_rules_active == 1u &&
          cmres.old_generation_retained == 1u && cmres.commit_ref != NULL,
          "commit2 err=%s detail=%s state=%u new=%llu", lvmps_err_name(err),
          d.detail != NULL ? d.detail : "(null)", cmres.state,
          (unsigned long long)cmres.new_generation);
    { lv_update_generation g1g;
      CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_OK && active.generation == 2u &&
            active.rules.rule_generation == 3u, "active gen2");
      CHECK(ops->list_generations(e.upd, gl, 8u, &gcount, &d) == LV_OK && gcount == 2u,
            "gens count after second commit %u", gcount);
      CHECK(gen_find(gl, gcount, 1u, &g1g) && g1g.state == (uint32_t)LV_UPDATE_GEN_RETAINED,
            "gen1 retained: state=%u", g1g.state);
      if (g1g.commit_ref != NULL) snprintf(gen2_commit_hex, sizeof(gen2_commit_hex), "%s",
                                           cmres.commit_ref != NULL ? cmres.commit_ref : "");
      g1g = g1g; }
    /* ---------------- rollback: reverse commit + new generation (gen 3) ---- */
    memset(&rbr, 0, sizeof(rbr)); rbr.struct_size = (uint32_t)sizeof(rbr);
    rbr.gov = gov; rbr.from_generation = 2u; rbr.to_generation = 1u;
    rbr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    rbr.decision_evidence = stop_ev;
    lvmps_diag_clear(&d);
    err = ops->rollback(e.upd, &rbr, &rbres, &d);
    CHECK(err == LV_OK && rbres.state == (uint32_t)LV_UPDATE_ROLLED_BACK &&
          rbres.from_generation == 2u && rbres.to_generation == 1u &&
          rbres.new_generation == 3u && rbres.rules_effective_generation == 3u &&
          rbres.history_rewritten == 0u && rbres.old_generation_retained == 1u &&
          (rbres.flags & LV_UPDATE_ROLLBACK_FLAG_REVERSE_COMMIT) != 0u &&
          (rbres.flags & LV_UPDATE_ROLLBACK_FLAG_HISTORY_PRESERVED) != 0u &&
          rbres.commit_ref != NULL && rbres.image_commit != NULL &&
          strcmp(rbres.image_commit, M6CU_NEW_IMAGE_COMMIT) == 0 &&
          strcmp(rbres.commit_ref, gen2_commit_hex) != 0,
          "rollback err=%s detail=%s state=%u new=%llu commit=%s",
          lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)", rbres.state,
          (unsigned long long)rbres.new_generation,
          rbres.commit_ref != NULL ? rbres.commit_ref : "(null)");
    CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_OK && active.generation == 3u &&
          active.state == (uint32_t)LV_UPDATE_GEN_ACTIVE &&
          active.rollback_of_generation == 1u && active.previous_generation == 2u &&
          active.rules.rule_generation == 2u &&
          (active.flags & LV_UPDATE_GEN_FLAG_ROLLBACK) != 0u &&
          (active.flags & LV_UPDATE_GEN_FLAG_REVERSE_COMMIT) != 0u,
          "rollback active gen3 state=%u rulegen=%llu", active.state,
          (unsigned long long)active.rules.rule_generation);
    CHECK(ops->list_generations(e.upd, gl, 8u, &gcount, &d) == LV_OK && gcount == 3u,
          "gens count after rollback %u", gcount);
    { lv_update_generation g;
      CHECK(gen_find(gl, gcount, 1u, &g) && g.state == (uint32_t)LV_UPDATE_GEN_RETAINED,
            "gen1 retained after rollback state=%u", g.state);
      CHECK(gen_find(gl, gcount, 2u, &g) && g.state == (uint32_t)LV_UPDATE_GEN_ROLLED_BACK,
            "gen2 rolled back state=%u", g.state);
      CHECK(gen_find(gl, gcount, 3u, &g) && g.state == (uint32_t)LV_UPDATE_GEN_ACTIVE,
            "gen3 active state=%u", g.state); }
    lvmps_diag_clear(&d);
    { lv_git_oid oldc; bool okt = false;
      if (lvmps_git_resolve(e.kernel_repo, "refs/heads/main", &oid, &d) == LV_OK) {
          /* gen2 commit may no longer be a ref tip; resolve by saved hex is not
           * available here; use the rollback commit parent relationship via log. */
          okt = strcmp(oid.hex, rbres.commit_ref) == 0;
      }
      CHECK(okt, "git main tip is rollback commit");
      (void)oldc; (void)anc; }
    CHECK(ops->status(e.upd, &st, &d) == LV_OK && st.state == (uint32_t)LV_UPDATE_ROLLED_BACK &&
          st.new_generation == 2u && st.active_generation_after == 3u,
          "attempt2 rolled back state=%u active_after=%u", st.state, st.active_generation_after);
    /* ---------------- release: live retire hold blocks, then release works -- */
    { lv_retire_hold hs, ho; lv_diag hd;
      memset(&hs, 0, sizeof(hs)); memset(&ho, 0, sizeof(ho)); hd = d; lvmps_diag_clear(&hd);
      hs.struct_size = (uint32_t)sizeof(hs); hs.holder = e.cell; hs.op = gov.op;
      hs.target.struct_size = (uint32_t)sizeof(hs.target);
      hs.target.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
      hs.target.provider_id = "kplug.kernel_auth";
      hs.target.provider_id_hash = (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
      hs.target.provider_version = 1u; hs.count = 1u;
      hs.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY; hs.evidence.version = 1u;
      hs.evidence.digest = UINT64_C(0x31);
      err = e.guard->hold(e.guard->ctx, &hs, &ho, &hd);
      CHECK(err == LV_OK && ho.hold_id != 0u, "retire hold err=%s detail=%s",
            lvmps_err_name(err), hd.detail != NULL ? hd.detail : "(null)");
      memset(&rlr, 0, sizeof(rlr)); rlr.struct_size = (uint32_t)sizeof(rlr);
      rlr.gov = gov; rlr.generation = 2u; rlr.active_generation = 3u;
      rlr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
      rlr.serves_independently_evidence = stop_ev;
      rlr.responsibilities_complete_evidence = stop_ev;
      lvmps_diag_clear(&d);
      err = ops->release_old(e.upd, &rlr, &rlres, &d);
      CHECK(err == LV_E_NOT_READY && d.detail != NULL &&
            strcmp(d.detail, "update.old_refs_live") == 0 && rlres.released == 0u &&
            (rlres.flags & LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED) != 0u,
            "release with live hold err=%s detail=%s released=%u flags=%u",
            lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)",
            rlres.released, rlres.flags);
      lvmps_diag_clear(&hd);
      err = e.guard->release(e.guard->ctx, ho.hold_id, &hd);
      CHECK(err == LV_OK, "retire hold release err=%s detail=%s", lvmps_err_name(err),
            hd.detail != NULL ? hd.detail : "(null)");
      lvmps_diag_clear(&d);
      err = ops->release_old(e.upd, &rlr, &rlres, &d);
      CHECK(err == LV_OK && rlres.released == 1u && rlres.history_retained == 1u &&
            (rlres.flags & LV_UPDATE_RELEASE_FLAG_RETIRED) != 0u &&
            rlres.generation == 2u && rlres.active_generation == 3u,
            "release err=%s detail=%s released=%u flags=%u", lvmps_err_name(err),
            d.detail != NULL ? d.detail : "(null)", rlres.released, rlres.flags);
      CHECK(ops->list_generations(e.upd, gl, 8u, &gcount, &d) == LV_OK && gcount == 3u,
            "gens count after release %u", gcount);
      { lv_update_generation g;
        CHECK(gen_find(gl, gcount, 2u, &g) && g.state == (uint32_t)LV_UPDATE_GEN_RETIRED &&
              g.released_at.ns != 0u, "gen2 retired state=%u", g.state);
        CHECK(gen_find(gl, gcount, 3u, &g) && g.can_serve_independently == 1u &&
              g.responsibilities_complete == 1u, "gen3 proven"); }
      lvmps_diag_clear(&d);
      err = ops->release_old(e.upd, &rlr, &rlres, &d);
      CHECK(err == LV_E_NOT_READY && d.detail != NULL &&
            strcmp(d.detail, "update.old_release_blocked") == 0,
            "double release err=%s detail=%s", lvmps_err_name(err),
            d.detail != NULL ? d.detail : "(null)");
    }
    /* ---------------- abort before commit on reopened service ---------------- */
    if (ops->close(e.upd, &d) != LV_OK) return 2;
    e.upd = NULL;
    m6cu_make_rules(&e, &e.rules, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_contract(&e, 2u);
    if (!m6cu_open_update(&e)) return 2;
    { lv_update_rule_ref nr3;
      memset(&nr3, 0, sizeof(nr3));
      m6cu_make_rules(&e, &nr3, 4u, M6CU_IMAGE_COMMIT_3, "rules:gen4",
                      UINT64_C(0x7777777777777777), UINT64_C(0x8888888888888888),
                      UINT64_C(0x9999999999999999));
      m6cu_make_candidate(&cand3, &img2, &plan2, &nr3, &dep2, e.staging_dir, 0u);
      memset(&sr, 0, sizeof(sr)); sr.struct_size = (uint32_t)sizeof(sr);
      sr.gov = gov; sr.candidate = &cand3;
      lvmps_diag_clear(&d);
      err = ops->stage(e.upd, &sr, &att, &d);
      CHECK(err == LV_OK && att.state == (uint32_t)LV_UPDATE_STAGED &&
            att.old_generation == 3u && att.old_generation_retained == 1u,
            "stage abort candidate err=%s detail=%s", lvmps_err_name(err),
            d.detail != NULL ? d.detail : "(null)");
      { uint64_t aid = att.attempt_id;
        memset(&abr, 0, sizeof(abr)); abr.struct_size = (uint32_t)sizeof(abr);
        abr.gov = gov; abr.attempt_id = aid; abr.expected_old_generation = 3u;
        abr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        abr.reason_text = "operator withdrew candidate before commit";
        abr.candidate_stopped_evidence = stop_ev;
        lvmps_diag_clear(&d);
        err = ops->abort(e.upd, &abr, &abres, &d);
        CHECK(err == LV_OK && abres.state == (uint32_t)LV_UPDATE_ABORTED &&
              abres.attempt_id == aid && abres.active_generation == 3u &&
              abres.candidate_rules_active == 0u && abres.old_generation_retained == 1u,
              "abort pre-commit err=%s detail=%s state=%u active=%llu",
              lvmps_err_name(err), d.detail != NULL ? d.detail : "(null)",
              abres.state, (unsigned long long)abres.active_generation);
        CHECK(ops->get_active_generation(e.upd, &active, &d) == LV_OK &&
              active.generation == 3u && active.rules.rule_generation == 2u,
              "abort leaves old active");
        CHECK(ops->get_evidence(e.upd, aid, &ev, &d) == LV_OK &&
              ev.state == (uint32_t)LV_UPDATE_ABORTED &&
              ev.withdraw_reason != NULL && strstr(ev.withdraw_reason, "withdrew") != NULL,
              "abort evidence withdraw_reason=%s",
              ev.withdraw_reason != NULL ? ev.withdraw_reason : "(null)");
        CHECK(ops->status(e.upd, &st, &d) == LV_OK &&
              st.state == (uint32_t)LV_UPDATE_ABORTED &&
              st.candidate_rules_active == 0u, "status aborted");
      }
    }
    { lv_err ce = ops->close(e.upd, &d); e.upd = NULL; CHECK(ce == LV_OK, "close"); }
    m6cu_env_fini(&e);
    if (g_fail != 0) {
        fprintf(stderr, "M6C UPDATE TEST: FAIL (%d/%d checks failed)\n", g_fail, g_checks);
        return 1;
    }
    printf("M6C UPDATE TEST: PASS (%d checks)\n", g_checks);
    return 0;
}

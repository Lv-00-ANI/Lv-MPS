/* LVMPS-NEG: reason=BINDING_STALE exit=1 side_effect=0 */
/* Commit CAS: after a candidate reaches CHECKED the current kernel auth
 * binding is replaced by a higher generation in the store; commit must fail
 * with update.old_kernel_auth_mismatch and must not publish a generation. */
#include "unit/m6c_update_test_util.h"
int main(void)
{
    static m6cu_env e; m6cu_flow f; lv_diag d; lv_err err;
    lv_update_a3_request a3r; lv_update_check_result ck;
    lv_update_commit_request cmr; lv_update_commit_result cmres;
    lv_update_attempt st; lv_update_generation active;
    lv_store_write_result wr; lv_git_oid oid;
    if (!m6cu_env_init(&e, "authrepl")) return 2;
    if (!m6cu_open_update(&e)) return 2;
    if (!m6cu_flow_init(&e, &f)) return 2;
    m6cu_make_a3_request(&f, &a3r);
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a3(e.upd, &a3r, &ck, &d);
    if (err != LV_OK || ck.passed != 1u) { m6cu_fail("A3 prerequisite", &d); return 2; }
    /* Replace the current KERNEL_COMPONENT AUTH_BINDING with generation 2. */
    e.binding.record_generation = 2u;
    e.binding.u.auth.provider_version = 2u;
    e.binding.content_hash = lvmps_binding_content_hash(&e.binding);
    memset(&wr, 0, sizeof(wr)); lvmps_diag_clear(&d);
    err = e.sops->put_binding(e.store, &e.binding, (uint32_t)LV_AT3_REPO_COMMIT, &wr, &d);
    if (err != LV_OK) { m6cu_fail("replace auth binding", &d); return 2; }
    memset(&cmr, 0, sizeof(cmr)); cmr.struct_size = (uint32_t)sizeof(cmr);
    cmr.gov = f.gov; cmr.attempt_id = f.att.attempt_id;
    cmr.expected_old_generation = 0u; cmr.expected_old_rule_generation = 1u;
    cmr.expected_old_kernel_auth_ref = M6CU_KERNEL_AUTH_REF;
    cmr.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cmr.decision_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    cmr.decision_evidence.version = 1u; cmr.decision_evidence.digest = UINT64_C(0x5A);
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->commit(e.upd, &cmr, &cmres, &d);
    if (!(err == LV_E_CONSTRAINT_CHANGED && d.status == LV_E_CONSTRAINT_CHANGED &&
          d.reason == LV_REASON_BINDING_STALE && d.detail != NULL &&
          strcmp(d.detail, "update.old_kernel_auth_mismatch") == 0)) {
        m6cu_fail("commit must reject replaced kernel auth", &d);
        return 2;
    }
    if (lvmps_update_service_ops_v1()->status(e.upd, &st, &d) != LV_OK ||
        st.state != (uint32_t)LV_UPDATE_CHECKED || st.new_generation != 0u) {
        fprintf(stderr, "attempt must remain CHECKED without new generation\n");
        return 2;
    }
    if (lvmps_update_service_ops_v1()->get_active_generation(e.upd, &active, &d) != LV_E_STALE_HANDLE) {
        fprintf(stderr, "no active generation after failed CAS\n");
        return 2;
    }
    lvmps_diag_clear(&d);
    if (lvmps_git_resolve(e.kernel_repo, "refs/heads/main", &oid, &d) == LV_OK) {
        fprintf(stderr, "kernel git ref must not advance on failed CAS\n");
        return 2;
    }
    m6cu_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=BINDING_STALE side_effect=0\n");
    return 1;
}

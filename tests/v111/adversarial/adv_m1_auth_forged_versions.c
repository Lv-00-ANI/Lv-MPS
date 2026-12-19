/* M1.C adversarial: forged/stale version tuples, cross-task tuple borrowing
 * and root identity must not produce an allow. Each single-field mutation of
 * the gate tuple is rejected with E_UNJUDGED/AUTH_MISSING, zero target
 * callback and a fault fact; the legitimate binding still works afterwards.
 */
#include "unit/m1_auth_test_util.h"

static int reject(m1au_result *r, const char *name, m1au_env *e, lv_cell_id actor,
                  uint32_t tag, uint64_t epoch, uint64_t sgen, uint64_t bgen,
                  uint64_t tgen, uint64_t authver) {
    lv_handle target;
    lv_gate_request req;
    m1au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint32_t f0 = m1au_fault_count(e);
    lv_err err = m1au_issue(e, actor, tag, &target);
    if (err == LV_OK) {
        err = m1au_request(e, actor, target, tag, (uint32_t)LV_EFFECT_NONE, 0u,
                           &req);
    }
    if (err == LV_OK) {
        m1au_fill_versions(&req, epoch, sgen, bgen, tgen, authver);
        err = m1au_invoke(e, &req, &obs, &report, &diag);
    }
    uint32_t f1 = m1au_fault_count(e);
    int ok = err == LV_E_UNJUDGED && diag.reason == LV_REASON_AUTH_MISSING &&
             obs.calls == 0 && obs.effects == 0 && f1 == f0 + 1u;
    m1au_check(r, name, ok, "err=%s reason=%s calls=%d faults=%u->%u",
               lvmps_err_name(err), lvmps_reason_name(diag.reason), obs.calls,
               f0, f1);
    return ok;
}

static int allow_once(m1au_result *r, const char *name, m1au_env *e,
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
    lv_cell_id ta, tb, troot;
    lv_auth_binding_record ba, bb;
    lv_err err;
    memset(&r, 0, sizeof(r));
    memset(&ba, 0, sizeof(ba));
    memset(&bb, 0, sizeof(bb));

    err = m1au_start(&e, LV_GATE_REQUIRE_AUTH, 128u);
    if (err != LV_OK) {
        m1au_check(&r, "start", 0, "err=%s", lvmps_err_name(err));
        return m1au_finish(&r, "auth_forged_versions");
    }
    err = m1au_make_task(&e, 8u, 2u, &ta);
    lv_err e2 = m1au_make_task(&e, 8u, 2u, &tb);
    lv_err e3 = m1au_make_task(&e, 8u, 2u, &troot);
    if (err == LV_OK) err = m1au_bind(&e, ta, 11u, 3u, 5u, &ba);
    if (e2 == LV_OK) e2 = m1au_bind(&e, tb, 22u, 2u, 2u, &bb);
    m1au_check(&r, "setup_bindings",
               err == LV_OK && e2 == LV_OK && e3 == LV_OK &&
                   ba.auth_version != 0u && bb.auth_version != 0u,
               "errs=%s/%s/%s", lvmps_err_name(err), lvmps_err_name(e2),
               lvmps_err_name(e3));

    /* Single-field forgeries on task A's tuple (gate tuple set to the forgery
     * so the gate pre-check passes and the AUTH hook must reject). */
    err = m1au_set_versions(&e, ta, 1u, 2u, 3u, 5u, ba.auth_version + 1u);
    reject(&r, "forged_auth_version_rejected", &e, ta, 0x3A00u, 1u, 2u, 3u, 5u,
           ba.auth_version + 1u);
    err = m1au_set_versions(&e, ta, 1u, 2u, 4u, 5u, ba.auth_version);
    reject(&r, "forged_binding_gen_rejected", &e, ta, 0x3A00u, 1u, 2u, 4u, 5u,
           ba.auth_version);
    err = m1au_set_versions(&e, ta, 1u, 2u, 3u, 6u, ba.auth_version);
    reject(&r, "forged_task_gen_rejected", &e, ta, 0x3A00u, 1u, 2u, 3u, 6u,
           ba.auth_version);
    /* Borrowing task B's valid tuple for task A must not reach B's binding. */
    err = m1au_set_versions(&e, ta, 1u, 2u, 2u, 2u, bb.auth_version);
    reject(&r, "forged_borrow_task_b_tuple_rejected", &e, ta, 0x3A00u, 1u, 2u,
           2u, 2u, bb.auth_version);
    /* Root identity with A's valid tuple: root has no binding of its own. */
    err = m1au_set_versions(&e, troot, 1u, 2u, 3u, 5u, ba.auth_version);
    reject(&r, "root_cannot_use_task_a_tuple", &e, troot, 0x3A00u, 1u, 2u, 3u,
           5u, ba.auth_version);

    /* Restore legitimate tuples: both bindings still work. */
    err = m1au_set_versions(&e, ta, 1u, 2u, 3u, 5u, ba.auth_version);
    lv_err se = m1au_set_versions(&e, tb, 1u, 2u, 2u, 2u, bb.auth_version);
    m1au_check(&r, "restore_versions", err == LV_OK && se == LV_OK,
               "errs=%s/%s", lvmps_err_name(err), lvmps_err_name(se));
    allow_once(&r, "task_a_still_allowed", &e, ta, 0x3A00u, 1u, 2u, 3u, 5u,
               ba.auth_version);
    allow_once(&r, "task_b_still_allowed", &e, tb, 0x3A00u, 1u, 2u, 2u, 2u,
               bb.auth_version);
    err = m1au_stop(&e);
    m1au_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1au_finish(&r, "auth_forged_versions");
}

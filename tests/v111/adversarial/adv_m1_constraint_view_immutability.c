/* M1.C adversarial: a compiled allow view must be immutable and must not
 * borrow the caller's entry buffer. Mutating the caller's entries/spec after
 * compile must not change installed enforcement, identity or content hash.
 */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_result r;
    m1cu_env e;
    lv_cell_id task;
    lv_allow_entry entries[2];
    lv_allow_view_info v1, v2, v3;
    lv_allow_binding b;
    lv_handle target;
    lv_gate_request req;
    m1cu_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    uint64_t saved_hash;
    lv_err err;
    memset(&r, 0, sizeof(r));
    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    memset(&v3, 0, sizeof(v3));
    memset(&b, 0, sizeof(b));

    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u);
    if (err != LV_OK) {
        m1cu_check(&r, "start", 0, "err=%s", lvmps_err_name(err));
        return m1cu_finish(&r, "constraint_view_immutability");
    }
    err = m1cu_make_task(&e, 8u, 2u, &task);
    entries[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3B00u, 2u);
    entries[1] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3B01u, 0u);
    if (err == LV_OK) err = m1cu_compile(&e, entries, 2u, &v1);
    saved_hash = v1.content_hash;
    m1cu_check(&r, "compile_original",
               err == LV_OK && v1.content_hash != 0u && v1.entry_count == 2u,
               "err=%s hash=%llx", lvmps_err_name(err),
               (unsigned long long)v1.content_hash);
    if (err != LV_OK) {
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_view_immutability");
    }

    /* Mutate the caller's buffer to try to widen/deny the compiled view. */
    entries[0].max_units = 100u;
    entries[0].flags = (uint32_t)LV_ALLOW_ENTRY_DENY;
    entries[1].target_type = 0x3B00u;
    if (err == LV_OK) err = m1cu_install(&e, task, &v1, &b);
    if (err == LV_OK) {
        err = m1cu_set_versions(&e, task, b.view_epoch, b.constraint_version);
    }
    m1cu_check(&r, "install_after_caller_mutation",
               err == LV_OK && b.content_hash == saved_hash,
               "err=%s hash=%llx", lvmps_err_name(err),
               (unsigned long long)b.content_hash);

    {
        uint32_t f0;
        uint32_t f1;
        m1cu_target_obs o2;
        lv_finish_report rp2;
        lv_diag d2;
        memset(&o2, 0, sizeof(o2));
        memset(&rp2, 0, sizeof(rp2));
        lvmps_diag_clear(&d2);
        f0 = m1cu_fault_count(&e);
        err = m1cu_issue(&e, task, 0x3B00u, &target);
        if (err == LV_OK) {
            err = m1cu_request(&e, task, target, 0x3B00u,
                               (uint32_t)LV_EFFECT_NONE, 3u, &req);
        }
        if (err == LV_OK) {
            m1cu_fill_versions(&req, b.view_epoch, b.constraint_version);
            err = m1cu_invoke(&e, &req, &o2, &rp2, &d2);
        }
        f1 = m1cu_fault_count(&e);
        m1cu_check(&r, "mutation_cannot_widen_max_units",
                   err == LV_E_OUT_OF_SCOPE &&
                       d2.reason == LV_REASON_OUT_OF_SCOPE && o2.calls == 0 &&
                       f1 == f0 + 1u,
                   "err=%s reason=%s calls=%d", lvmps_err_name(err),
                   lvmps_reason_name(d2.reason), o2.calls);
    }
    {
        lv_err e2 = m1cu_issue(&e, task, 0x3B00u, &target);
        if (e2 == LV_OK) {
            e2 = m1cu_request(&e, task, target, 0x3B00u,
                              (uint32_t)LV_EFFECT_NONE, 2u, &req);
        }
        if (e2 == LV_OK) {
            m1cu_fill_versions(&req, b.view_epoch, b.constraint_version);
            e2 = m1cu_invoke(&e, &req, &obs, &report, &diag);
        }
        m1cu_check(&r, "mutation_cannot_flip_allow_to_deny",
                   e2 == LV_OK && obs.calls == 1 && obs.effects == 1,
                   "err=%s calls=%d", lvmps_err_name(e2), obs.calls);
    }
    {
        lv_err e3 = m1cu_issue(&e, task, 0x3B01u, &target);
        if (e3 == LV_OK) {
            e3 = m1cu_request(&e, task, target, 0x3B01u,
                              (uint32_t)LV_EFFECT_NONE, 0u, &req);
        }
        if (e3 == LV_OK) {
            m1cu_fill_versions(&req, b.view_epoch, b.constraint_version);
            e3 = m1cu_invoke(&e, &req, &obs, &report, &diag);
        }
        m1cu_check(&r, "second_entry_original_key_preserved",
                   e3 == LV_OK && obs.calls == 1 && obs.effects == 1,
                   "err=%s calls=%d", lvmps_err_name(e3), obs.calls);
    }
    {
        lv_allow_binding g;
        memset(&g, 0, sizeof(g));
        err = e.ops->get_binding(e.ops->ctx, &task, &g, &e.diag);
        m1cu_check(&r, "binding_hash_unchanged",
                   err == LV_OK && g.content_hash == saved_hash,
                   "err=%s hash=%llx", lvmps_err_name(err),
                   (unsigned long long)g.content_hash);
    }
    /* Recompiling the mutated caller buffer yields a different view/hash,
     * proving the earlier hash was over the original canonical snapshot. */
    err = m1cu_compile(&e, entries, 2u, &v2);
    m1cu_check(&r, "mutated_buffer_compiles_to_different_hash",
               err == LV_OK && v2.content_hash != saved_hash &&
                   v2.view_id != v1.view_id,
               "err=%s hash=%llx", lvmps_err_name(err),
               (unsigned long long)v2.content_hash);
    entries[0] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3B00u, 2u);
    entries[1] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3B01u, 0u);
    err = m1cu_compile(&e, entries, 2u, &v3);
    m1cu_check(&r, "original_entries_recompile_same_hash",
               err == LV_OK && v3.content_hash == saved_hash,
               "err=%s hash=%llx", lvmps_err_name(err),
               (unsigned long long)v3.content_hash);
    err = m1cu_stop(&e);
    m1cu_check(&r, "stop_clean", err == LV_OK, "err=%s", lvmps_err_name(err));
    return m1cu_finish(&r, "constraint_view_immutability");
}

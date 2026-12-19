/* M1.C adversarial: bounded view/entry capacity. Exhausting the compiled
 * entry pool or compiled view table returns E_POOL_FULL/CAPACITY (explicit
 * fail-closed, never silent eviction); existing views keep enforcing and a
 * fresh service lifetime resets the bounds.
 */
#include "unit/m1_constraint_test_util.h"

int main(void) {
    m1cu_result r;
    m1cu_env e;
    lv_cell_id task;
    lv_allow_view_info views[256];
    lv_allow_entry one = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3D00u, 0u);
    lv_allow_entry many[64];
    lv_err err;
    int i;
    memset(&r, 0, sizeof(r));

    /* Lifetime 1: entry pool (4096 entries) exhausted by 64 views x 64 entries. */
    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u);
    if (err == LV_OK) err = m1cu_make_task(&e, 8u, 2u, &task);
    m1cu_check(&r, "lifetime1_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_capacity");
    }
    for (i = 0; i < 64; ++i) {
        many[i] = m1cu_allow((uint32_t)LV_EFFECT_NONE, 0x3D00u,
                             (uint64_t)(i % 3));
    }
    int ok64 = 0;
    for (i = 0; i < 64; ++i) {
        if (m1cu_compile(&e, many, 64u, &views[i]) == LV_OK) ok64++;
    }
    lv_allow_view_info over;
    memset(&over, 0, sizeof(over));
    lv_diag diag_over;
    lv_err over_err;
    {
        lv_allow_view_spec spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        spec.entry_count = 1u;
        spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
        spec.entries = &one;
        lvmps_diag_clear(&diag_over);
        over_err = e.ops->compile(e.ops->ctx, &spec, &over, &diag_over);
    }
    {
        lv_constraint_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        lv_err serr = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m1cu_check(&r, "entry_pool_capacity_explicit",
                   ok64 == 64 && over_err == LV_E_POOL_FULL &&
                       diag_over.reason == LV_REASON_CAPACITY &&
                       over.view_id == 0u && serr == LV_OK &&
                       st.views_compiled == 64u,
                   "ok64=%d over=%s reason=%s compiled=%llu", ok64,
                   lvmps_err_name(over_err),
                   lvmps_reason_name(diag_over.reason),
                   (unsigned long long)st.views_compiled);
    }
    /* Existing view still installs and enforces after capacity exhaustion. */
    {
        lv_allow_binding b;
        lv_handle target;
        lv_gate_request req;
        m1cu_target_obs obs;
        lv_finish_report report;
        lv_diag diag;
        memset(&b, 0, sizeof(b));
        err = m1cu_install(&e, task, &views[0], &b);
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task, b.view_epoch,
                                    b.constraint_version);
        }
        if (err == LV_OK) err = m1cu_issue(&e, task, 0x3D00u, &target);
        if (err == LV_OK) {
            err = m1cu_request(&e, task, target, 0x3D00u,
                               (uint32_t)LV_EFFECT_NONE, 0u, &req);
        }
        if (err == LV_OK) {
            m1cu_fill_versions(&req, b.view_epoch, b.constraint_version);
            err = m1cu_invoke(&e, &req, &obs, &report, &diag);
        }
        m1cu_check(&r, "existing_view_still_enforced",
                   err == LV_OK && obs.calls == 1 && obs.effects == 1,
                   "err=%s calls=%d", lvmps_err_name(err), obs.calls);
    }
    err = m1cu_stop(&e);
    m1cu_check(&r, "lifetime1_stop", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    /* Lifetime 2: view table (256 views) exhausted by single-entry views. */
    err = m1cu_start(&e, LV_GATE_REQUIRE_CHECK, 64u);
    if (err == LV_OK) err = m1cu_make_task(&e, 8u, 2u, &task);
    m1cu_check(&r, "lifetime2_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        (void)m1cu_stop(&e);
        return m1cu_finish(&r, "constraint_capacity");
    }
    int ok256 = 0;
    for (i = 0; i < 256; ++i) {
        if (m1cu_compile(&e, &one, 1u, &views[i]) == LV_OK) ok256++;
    }
    {
        lv_allow_view_spec spec;
        lv_allow_view_info over2;
        lv_diag d2;
        memset(&spec, 0, sizeof(spec));
        memset(&over2, 0, sizeof(over2));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
        spec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
        spec.entry_count = 1u;
        spec.entry_size = (uint32_t)sizeof(lv_allow_entry);
        spec.entries = &one;
        lvmps_diag_clear(&d2);
        lv_err e2 = e.ops->compile(e.ops->ctx, &spec, &over2, &d2);
        lv_constraint_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        lv_err se = e.ops->stats(e.ops->ctx, &st, &e.diag);
        m1cu_check(&r, "view_table_capacity_explicit",
                   ok256 == 256 && e2 == LV_E_POOL_FULL &&
                       d2.reason == LV_REASON_CAPACITY && over2.view_id == 0u &&
                       se == LV_OK && st.views_compiled == 256u,
                   "ok256=%d over=%s reason=%s compiled=%llu", ok256,
                   lvmps_err_name(e2), lvmps_reason_name(d2.reason),
                   (unsigned long long)st.views_compiled);
    }
    {
        lv_allow_binding b;
        lv_handle target;
        lv_gate_request req;
        m1cu_target_obs obs;
        lv_finish_report report;
        lv_diag diag;
        memset(&b, 0, sizeof(b));
        err = m1cu_install(&e, task, &views[0], &b);
        if (err == LV_OK) {
            err = m1cu_set_versions(&e, task, b.view_epoch,
                                    b.constraint_version);
        }
        if (err == LV_OK) err = m1cu_issue(&e, task, 0x3D00u, &target);
        if (err == LV_OK) {
            err = m1cu_request(&e, task, target, 0x3D00u,
                               (uint32_t)LV_EFFECT_NONE, 0u, &req);
        }
        if (err == LV_OK) {
            m1cu_fill_versions(&req, b.view_epoch, b.constraint_version);
            err = m1cu_invoke(&e, &req, &obs, &report, &diag);
        }
        m1cu_check(&r, "existing_view_still_enforced_lifetime2",
                   err == LV_OK && obs.calls == 1 && obs.effects == 1,
                   "err=%s calls=%d", lvmps_err_name(err), obs.calls);
    }
    err = m1cu_stop(&e);
    m1cu_check(&r, "lifetime2_stop", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    return m1cu_finish(&r, "constraint_capacity");
}

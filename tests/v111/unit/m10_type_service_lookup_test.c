/* lv-MPS v1.11 M10 WP-09 unit test: internal type-service instance lookup
 * used by the assembly default stage-8 verifier (WP-08). Verifies exact
 * (CellCore, gate) resolution across multiple live instances, fail-closed
 * unregistered/mismatched lookups and deregistration on plugin fini. */
#include "unit/m2_type_test_util.h"
#include "internal/type/type_service_lookup.h"

int main(void)
{
    m1ty_result tc;
    m1ty_env e1;
    m1ty_env e2;
    lv_err err;
    const lv_type_system_ops *ops = NULL;
    lv_diag diag;

    memset(&tc, 0, sizeof(tc));
    memset(&e1, 0, sizeof(e1));
    memset(&e2, 0, sizeof(e2));
    lvmps_diag_clear(&diag);
    err = m1ty_env_start(&e1, 1, 1);
    m1ty_check(&tc, "fixture_e1_start", err == LV_OK && e1.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m10_type_service_lookup_test");
    }
    err = m1ty_env_start(&e2, 1, 1);
    m1ty_check(&tc, "fixture_e2_start", err == LV_OK && e2.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e1);
        return m1ty_finish(&tc, "m10_type_service_lookup_test");
    }

    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(e1.cells, e1.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_e1_exact",
               err == LV_OK && ops == e1.ts && ops->ctx == e1.ts->ctx &&
                   ops->api_version == 3u &&
                   ops->register_derived_type != NULL &&
                   ops->compare_snapshot != NULL,
               "err=%s ops=%p want=%p", lvmps_err_name(err),
               (const void *)ops, (const void *)e1.ts);

    ops = NULL;
    err = lvmps_type_service_lookup(e2.cells, e2.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_e2_distinct_instance",
               err == LV_OK && ops == e2.ts && ops != e1.ts &&
                   ops->ctx != e1.ts->ctx,
               "err=%s", lvmps_err_name(err));

    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(e1.cells, e2.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_mismatched_key_fails_closed",
               err == LV_E_NOT_READY && ops == NULL &&
                   diag.reason == LV_REASON_NOT_READY,
               "err=%s reason=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason));

    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(e2.cells, e1.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_mismatched_gate_fails_closed",
               err == LV_E_NOT_READY && ops == NULL,
               "err=%s", lvmps_err_name(err));

    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(NULL, e1.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_null_cells_internal",
               err == LV_E_INTERNAL && ops == NULL &&
                   diag.reason == LV_REASON_INTERNAL,
               "err=%s", lvmps_err_name(err));
    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(e1.cells, NULL, &ops, &diag);
    m1ty_check(&tc, "lookup_null_gate_internal",
               err == LV_E_INTERNAL && ops == NULL,
               "err=%s", lvmps_err_name(err));
    err = lvmps_type_service_lookup(e1.cells, e1.gate, NULL, &diag);
    m1ty_check(&tc, "lookup_null_out_internal",
               err == LV_E_INTERNAL, "err=%s", lvmps_err_name(err));

    m1ty_env_stop(&e1);
    ops = (const lv_type_system_ops *)(uintptr_t)1u;
    err = lvmps_type_service_lookup(e1.cells, e1.gate, &ops, &diag);
    m1ty_check(&tc, "lookup_after_fini_fails_closed",
               err == LV_E_NOT_READY && ops == NULL,
               "err=%s", lvmps_err_name(err));
    ops = NULL;
    err = lvmps_type_service_lookup(e2.cells, e2.gate, &ops, &diag);
    m1ty_check(&tc, "surviving_instance_still_resolves",
               err == LV_OK && ops == e2.ts,
               "err=%s", lvmps_err_name(err));

    m1ty_env_stop(&e2);
    return m1ty_finish(&tc, "m10_type_service_lookup_test");
}

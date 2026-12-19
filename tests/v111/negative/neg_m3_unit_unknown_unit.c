/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* MPS-21 negative: get_unit for an unregistered key is E_OUT_OF_SCOPE /
 * MISSING_COVERAGE / unit.unknown and does not allocate or mutate a record. */
#include "unit/m3_unit_test_util.h"

int main(void)
{
    m3u_env e;
    lv_unit_record got;
    lv_unit_key key;
    lv_unit_stats s0;
    lv_unit_stats s1;
    lv_diag d;
    lv_err err;
    int ok;
    if (m3u_start(&e) != LV_OK) {
        return 0;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.unit_id = "ghost";
    key.unit_version = 1u;
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    memset(&d, 0, sizeof(d));
    (void)m3u_stats(&e, &s0);
    err = e.ops->get_unit(e.ops->ctx, &key, &got, &d);
    (void)m3u_stats(&e, &s1);
    ok = err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_MISSING_COVERAGE &&
         d.detail != NULL &&
         strcmp(d.detail, LVMPS_DETAIL_UNIT_UNKNOWN) == 0 &&
         got.layer_valid == 0u && got.unit_id == NULL &&
         s0.units == 0u && s1.units == 0u && s1.registrations == 0u;
    m3u_stop(&e);
    return m3u_neg_result(ok, "E_OUT_OF_SCOPE");
}

/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M3.B slots negative: a duplicate (realm, service_key) slot is rejected with
 * E_TYPE_MISMATCH/TYPE_MISMATCH/slot.duplicate; the original slot is kept. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_slot_spec spec;
    lv_slot_info list[4];
    uint64_t slot1 = 0u;
    uint64_t slot2 = 0u;
    size_t count = 0u;
    int detail_ok;

    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_create_slot(&e, "svc.neg.dup", "m3.demo", &slot1) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.realm = M3SH_REALM;
    spec.service_key = "svc.neg.dup";
    spec.protocol_id = "m3.demo";
    err = e.slots->create_slot(e.slots->ctx, &spec, &slot2, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_DUPLICATE) == 0;
    if (err == LV_E_TYPE_MISMATCH &&
        e.diag.reason == LV_REASON_TYPE_MISMATCH && detail_ok &&
        slot2 == 0u) {
        memset(list, 0, sizeof(list));
        count = 0u;
        if (e.slots->list_slots(e.slots->ctx, M3SH_REALM, list, 4u, &count,
                                &e.diag) == LV_OK &&
            count == 1u && list[0].slot_id == slot1) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

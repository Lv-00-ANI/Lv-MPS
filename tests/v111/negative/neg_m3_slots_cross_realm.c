/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* M3.B slots negative: resolving by a bare service key in another realm must
 * never hit the slot of this realm; the result is E_OUT_OF_SCOPE /
 * MISSING_COVERAGE / slot.unknown and the real binding is untouched. */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    lv_err err;
    lv_cell_id provider;
    lv_slot_binding b;
    lv_slot_binding rb;
    lv_slot_binding before;
    uint64_t slot_id = 0u;
    int detail_ok;

    memset(&b, 0, sizeof(b));
    memset(&rb, 0, sizeof(rb));
    memset(&before, 0, sizeof(before));
    if (m3sh_start(&e, 4u, 8u, 4u, 4u) != LV_OK) {
        return 2;
    }
    if (m3sh_make_cell(&e, &provider) != LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (m3sh_setup_direct(&e, "svc.neg.realm", provider, &slot_id, &b) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    if (e.slots->get_binding(e.slots->ctx, slot_id, &before, &e.diag) !=
        LV_OK) {
        m3sh_stop(&e);
        return 2;
    }
    err = e.slots->resolve(e.slots->ctx, M3SH_REALM ^ UINT64_C(0x1000),
                           "svc.neg.realm", &rb, &e.diag);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_UNKNOWN) == 0;
    if (err == LV_E_OUT_OF_SCOPE &&
        e.diag.reason == LV_REASON_MISSING_COVERAGE && detail_ok &&
        rb.binding_gen == 0u && rb.provider.realm == 0u) {
        lv_slot_binding after;
        memset(&after, 0, sizeof(after));
        if (e.slots->get_binding(e.slots->ctx, slot_id, &after, &e.diag) ==
                LV_OK &&
            after.binding_gen == before.binding_gen &&
            m3sh_cell_eq(after.provider, before.provider) &&
            after.state == (uint32_t)LV_SLOT_STATE_BOUND) {
            printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
            m3sh_stop(&e);
            return 1;
        }
    }
    m3sh_stop(&e);
    return 2;
}

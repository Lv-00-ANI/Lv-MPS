/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M2 negative: a tampered snapshot payload byte is rejected by the payload
 * hash with E_TYPE_MISMATCH, leaving the registry unchanged. */
#include "unit/m2_type_test_util.h"

int main(void)
{
    m1ty_env e;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    uint8_t *mut = NULL;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_err err;
    lv_err e1;
    int ok;

    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    memset(&before, 0, sizeof(before));
    before.struct_size = (uint32_t)sizeof(before);
    (void)e.ts->stats(e.ts->ctx, &before, &e.diag);
    err = m2ty_export(&e, &snap, &snap_len, NULL);
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    mut = (uint8_t *)malloc(snap_len);
    if (mut == NULL) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    memcpy(mut, snap, snap_len);
    mut[snap_len - 1u] ^= 0x01u;
    e1 = m2ty_import(&e, mut, snap_len, 0u, NULL);
    memset(&after, 0, sizeof(after));
    after.struct_size = (uint32_t)sizeof(after);
    (void)e.ts->stats(e.ts->ctx, &after, &e.diag);
    ok = e1 == LV_E_TYPE_MISMATCH &&
         after.type_count == before.type_count &&
         after.checker_count == before.checker_count;
    free(mut);
    free(snap);
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

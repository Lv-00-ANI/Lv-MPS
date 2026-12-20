/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=1 side_effect=0 */
/* M10 WP-09 negative: compare_snapshot rejects malformed, unsupported and
 * hash-tampered anchor containers with the existing snapshot.* detail
 * tokens, leaves the output untouched and never mutates the registry. */
#include "unit/m10_type_test_util.h"

static int expect_anchor_error(m1ty_env *e, const uint8_t *buf, size_t len,
                               lv_reason want_reason, const char *want_detail,
                               lv_type_snapshot_diff *d)
{
    lv_err err;
    d->equal = 0xDEADu;
    d->first_diff_offset = UINT64_C(0xDEADBEEF);
    err = e->ts->compare_snapshot(e->ts->ctx, (lv_bytes_in){buf, len}, d,
                                  &e->diag);
    return err == LV_E_TYPE_MISMATCH &&
           e->diag.reason == want_reason && e->diag.detail != NULL &&
           strcmp(e->diag.detail, want_detail) == 0 &&
           d->equal == 0xDEADu &&
           d->first_diff_offset == UINT64_C(0xDEADBEEF);
}

int main(void)
{
    m1ty_env e;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    uint8_t *mut = NULL;
    lv_type_snapshot_diff d;
    lv_diag diag;
    lv_err err;
    int ok = 1;

    memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d);
    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_export(&e, &snap, &snap_len, NULL);
    if (err != LV_OK || snap == NULL || snap_len < 80u) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    mut = (uint8_t *)malloc(snap_len);
    if (mut == NULL) {
        free(snap);
        m1ty_env_stop(&e);
        return 2;
    }
    /* bad magic */
    memcpy(mut, snap, snap_len);
    mut[0] ^= 0x01u;
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_MALFORMED, &d);
    /* unsupported format */
    memcpy(mut, snap, snap_len);
    m2ty_put_u32le(mut + 8, 2u);
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_VERSION, &d);
    /* unsupported schema */
    memcpy(mut, snap, snap_len);
    m2ty_put_u32le(mut + 12, 2u);
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_VERSION, &d);
    /* unsupported type contract */
    memcpy(mut, snap, snap_len);
    m2ty_put_u32le(mut + 16, 2u);
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_VERSION_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_VERSION, &d);
    /* truncated container */
    ok = ok && expect_anchor_error(&e, snap, snap_len - 1u,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_MALFORMED, &d);
    /* reserved header flags non-zero */
    memcpy(mut, snap, snap_len);
    m2ty_put_u32le(mut + 20, 1u);
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_MALFORMED, &d);
    /* payload length inconsistent */
    memcpy(mut, snap, snap_len);
    m2ty_put_u64le(mut + 40, m2ty_get_u64le(snap + 40) + 1u);
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_MALFORMED, &d);
    /* payload byte tampered without fixing hashes */
    memcpy(mut, snap, snap_len);
    mut[snap_len - 1u] ^= 0x01u;
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_HASH, &d);
    /* snapshot_hash tampered */
    memcpy(mut, snap, snap_len);
    mut[56] ^= 0x01u;
    ok = ok && expect_anchor_error(&e, mut, snap_len,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_HASH, &d);
    /* empty / NULL anchor is malformed */
    ok = ok && expect_anchor_error(&e, NULL, 0u,
                                   LV_REASON_TYPE_MISMATCH,
                                   LVMPS_DETAIL_SNAPSHOT_MALFORMED, &d);
    /* bad args: NULL out / bad struct_size / non-zero flags -> E_INTERNAL */
    lvmps_diag_clear(&diag);
    ok = ok && e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){snap, snap_len},
                                     NULL, &diag) == LV_E_INTERNAL;
    d.struct_size = 1u;
    ok = ok && e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){snap, snap_len},
                                     &d, &diag) == LV_E_INTERNAL;
    d.struct_size = (uint32_t)sizeof(d);
    d.flags = 1u;
    ok = ok && e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){snap, snap_len},
                                     &d, &diag) == LV_E_INTERNAL;
    /* registry unchanged after all rejected comparisons */
    ok = ok && m10ty_export_equal(&e, snap, snap_len);
    free(mut);
    free(snap);
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_TYPE_MISMATCH side_effect=0\n");
    return 1;
}

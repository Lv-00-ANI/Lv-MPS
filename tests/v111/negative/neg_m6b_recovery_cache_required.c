/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Negative: NORMAL_MIGRATION without the long-term cache withdraws
 * (cache_required); it never recomputes a substitute or reports completion. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_material mat;
    static const uint8_t bytes[4] = {'a', 'b', 'c', 'd'};
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;

    if (!m6brec_start(&e, "negcache", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    memset(&mat, 0, sizeof(mat));
    mat.struct_size = (uint32_t)sizeof(mat);
    mat.key.struct_size = (uint32_t)sizeof(mat.key);
    mat.key.representation_version = LVMPS_CACHE_REPRESENTATION_V1;
    mat.key.type_id = UINT64_C(0x1001);
    mat.key.type_version = 1u;
    mat.key.content_hash = UINT64_C(0xABCD);
    mat.key.cache_digest = lvmps_fnv1a64(bytes, sizeof(bytes));
    mat.key.created_by = 1u;
    mat.rebuilt_bytes.ptr = bytes;
    mat.rebuilt_bytes.len = sizeof(bytes);
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_NORMAL_MIGRATION,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.materials = &mat;
    req.material_count = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_NOT_READY || e.diag.reason != LV_REASON_MISSING_COVERAGE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED) != 0 ||
        rep.state != (uint32_t)LV_RECOVERY_BLOCKED ||
        rep.cache_missing != 1u || rep.cache_checked != 0u ||
        (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) != 0u) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

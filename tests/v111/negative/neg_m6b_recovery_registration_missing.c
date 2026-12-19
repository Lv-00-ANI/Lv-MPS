/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Negative: an instance whose registration object is absent at the anchor is
 * blocked (registration_missing), never silently rebuilt from cache/log. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_instance inst;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;

    memset(&inst, 0, sizeof(inst));
    if (!m6brec_start(&e, "negreg", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e)) {
        m6brec_stop(&e);
        return 2;
    }
    inst.struct_size = (uint32_t)sizeof(inst);
    inst.cell = (lv_cell_id){M6BREC_REALM, 0x401u, 1u};
    inst.instance_generation = 1u;
    inst.state = (uint32_t)LV_RECOVERY_INSTANCE_LOST;
    inst.image_commit = "0123456789abcdef0123456789abcdef01234567";
    inst.image_ref = 3u;
    inst.registration_name = "inst.absent";
    inst.registration_digest.algorithm = LVMPS_DIGEST_SHA256;
    inst.registration_digest.bytes[0] = 7u;
    if (m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.instances = &inst;
    req.instance_count = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_NOT_READY || e.diag.reason != LV_REASON_MISSING_COVERAGE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_REGISTRATION_MISSING) != 0 ||
        rep.state != (uint32_t)LV_RECOVERY_BLOCKED ||
        rep.blocked_instances != 1u || rep.rebuilt_instances != 0u ||
        rep.alive_instances != 0u) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

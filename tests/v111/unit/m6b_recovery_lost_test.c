/* M6b.B recovery unit test: LOST instance rebuild verifies the pinned
 * ProgramImage artifacts through the real artifact service (dev zone under
 * /var/tmp); missing artifact service / mismatched artifact / mismatched
 * registration image_commit block the instance and never report it rebuilt. */
#include "unit/m6b_recovery_test_util.h"

static void m6brec_lost_item(lv_recovery_instance *inst, const char *reg_name,
                             const char *image_commit)
{
    memset(inst, 0, sizeof(*inst));
    inst->struct_size = (uint32_t)sizeof(*inst);
    inst->cell = (lv_cell_id){M6BREC_REALM, 0x501u, 1u};
    inst->instance_generation = 1u;
    inst->state = (uint32_t)LV_RECOVERY_INSTANCE_LOST;
    inst->image_commit = image_commit;
    inst->image_ref = 5u;
    inst->registration_name = reg_name;
}

static lv_err m6brec_run_lost(m6brec_env *e, const lv_recovery_request *req,
                              lv_recovery_report *rep)
{
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_recovery_ops_v1()->run(e->rec, req, rep, &e->diag);
}

int main(void)
{
    m6brec_result tc;
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_instance inst;
    lv_store_registration_artifact arts[2];
    lv_digest dig;
    lv_digest dig_missing;
    uint64_t asize = 0u;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    static const uint8_t payload[8] = {'p', 'l', 'u', 'g', 'i', 'n', '0', '1'};
    static const uint8_t missing_payload[7] = {'m', 'i', 's', 's', 'i', 'n', 'g'};
    const char *commit = "0123456789abcdef0123456789abcdef01234567";
    lv_err err;

    memset(&tc, 0, sizeof(tc));
    memset(arts, 0, sizeof(arts));
    if (!m6brec_start(&e, "lost", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_start_art(&e) ||
        !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e)) {
        m6brec_stop(&e);
        return 2;
    }
    if (!m6brec_put_artifact(&e, "plug/a.so", payload, sizeof(payload), &dig,
                             &asize)) {
        m6brec_stop(&e);
        return 2;
    }
    arts[0].name = "plug/a.so";
    arts[0].digest = dig;
    arts[0].size = asize;
    m6brec_lost_item(&inst, "inst.lost", commit);
    if (!m6brec_publish_registration(&e, &inst, commit, arts, 1u)) {
        m6brec_stop(&e);
        return 2;
    }
    if (m6brec_open_rec_art(&e, 1) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.instances = &inst;
    req.instance_count = 1u;
    err = m6brec_run_lost(&e, &req, &rep);
    m6brec_check(&tc, "lost: artifact verified -> rebuilt, COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.rebuilt_instances == 1u && rep.blocked_instances == 0u &&
                 rep.alive_instances == 0u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0u,
                 "err=%u state=%u rebuilt=%u blocked=%u detail=%s loc=%s",
                 (unsigned)err, rep.state, rep.rebuilt_instances,
                 rep.blocked_instances,
                 e.diag.detail == NULL ? "" : e.diag.detail,
                 e.diag.location == NULL ? "" : e.diag.location);
    /* Mismatched image_commit between registration and instance input. */
    inst.image_commit = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    err = m6brec_run_lost(&e, &req, &rep);
    m6brec_check(&tc, "lost: image_commit mismatch -> registration_mismatch",
                 err == LV_E_TYPE_MISMATCH &&
                 m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 rep.blocked_instances == 1u && rep.rebuilt_instances == 0u,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    inst.image_commit = commit;
    /* Registration referencing an artifact that is not in the dev area. */
    {
        lv_recovery_instance inst2;
        memset(&dig_missing, 0, sizeof(dig_missing));
        lvmps_sha256(missing_payload, sizeof(missing_payload),
                     dig_missing.bytes);
        dig_missing.algorithm = LVMPS_DIGEST_SHA256;
        memset(arts, 0, sizeof(arts));
        arts[0].name = "plug/missing.so";
        arts[0].digest = dig_missing;
        arts[0].size = sizeof(missing_payload);
        m6brec_lost_item(&inst2, "inst.lost2", commit);
        if (!m6brec_publish_registration(&e, &inst2, commit, arts, 1u)) {
            m6brec_check(&tc, "lost: publish missing-artifact registration", 0,
                         "publish failed");
        } else {
            lv_recovery_instance old = inst;
            req.instances = &inst2;
            err = m6brec_run_lost(&e, &req, &rep);
            m6brec_check(&tc, "lost: missing artifact -> artifact_mismatch",
                         err == LV_E_TYPE_MISMATCH &&
                         m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                        LV_REASON_TYPE_MISMATCH,
                                        LVMPS_RECOVERY_DETAIL_ARTIFACT_MISMATCH) &&
                         rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                         rep.blocked_instances == 1u &&
                         rep.rebuilt_instances == 0u,
                         "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                         e.diag.detail == NULL ? "" : e.diag.detail);
            inst = old;
            req.instances = &inst;
        }
    }
    /* No artifact service configured: LOST instance blocked. */
    m6brec_close_rec(&e);
    if (m6brec_open_rec_art(&e, 0) != LV_OK) {
        m6brec_check(&tc, "lost: reopen without artifact ops", 0, "open failed");
    } else {
        err = m6brec_run_lost(&e, &req, &rep);
        m6brec_check(&tc, "lost: no artifact service -> artifact_unavailable",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_RECOVERY_DETAIL_ARTIFACT_UNAVAILABLE) &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                     rep.blocked_instances == 1u && rep.rebuilt_instances == 0u,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
    }
    m6brec_stop(&e);
    return m6brec_finish(&tc, "m6b_recovery_lost");
}

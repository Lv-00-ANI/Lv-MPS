/* M6b.B recovery unit test: D-4 structure-layer retirement records are
 * applied after snapshot import/re-export and retired (type/checker id,
 * version) pairs are never resurrected; snapshot/retirement conflicts fail
 * closed instead of silently choosing one side. */
#include "unit/m6b_recovery_test_util.h"

#define M6BREC_RET_TYPE UINT64_C(0x6001)
#define M6BREC_RET_TAG 0x6001u
#define M6BREC_RET_CK_V1_HASH UINT64_C(0xA1)
#define M6BREC_RET_CK_V2_HASH UINT64_C(0xA2)
#define M6BREC_DETAIL_RETIRED "retire.retired"

static lv_err m6brec_run_ret(m6brec_env *e, const lv_recovery_request *req,
                             lv_recovery_report *rep)
{
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_recovery_ops_v1()->run(e->rec, req, rep, &e->diag);
}

static void m6brec_ret_type_record(lvmps_recovery_retirement *rec,
                                   uint64_t type_version, uint64_t content_hash)
{
    lvmps_recovery_retirement_init(rec, LVMPS_RECOVERY_RETIREMENT_KIND_TYPE);
    rec->type_id = M6BREC_RET_TYPE;
    rec->type_version = type_version;
    rec->type_content_hash = content_hash;
    (void)snprintf(rec->retired_by, sizeof(rec->retired_by), "operator");
    (void)snprintf(rec->reason, sizeof(rec->reason), "test retirement");
    rec->retired_at.boot_generation = lvmps_boot_generation();
    rec->retired_at.ns = 123u;
    rec->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    rec->evidence.version = 1u;
    rec->evidence.digest = UINT64_C(0x51);
    rec->evidence.data = NULL;
    rec->evidence.len = 0u;
}

static void m6brec_ret_checker_record(lvmps_recovery_retirement *rec,
                                      uint32_t version, uint64_t hash)
{
    char id[96];
    lvmps_recovery_retirement_init(rec, LVMPS_RECOVERY_RETIREMENT_KIND_CHECKER);
    (void)snprintf(id, sizeof(id), "user.m2ty.checker.ret.v%u", version);
    (void)snprintf(rec->checker_id, sizeof(rec->checker_id), "%s", id);
    rec->checker_id_hash = lvmps_fnv1a64(id, strlen(id));
    rec->checker_version = version;
    rec->checker_path_class = (uint32_t)LV_CHECKER_FAST;
    rec->checker_content_hash = hash;
    (void)snprintf(rec->retired_by, sizeof(rec->retired_by), "operator");
    (void)snprintf(rec->reason, sizeof(rec->reason), "test retirement");
    rec->retired_at.boot_generation = lvmps_boot_generation();
    rec->retired_at.ns = 123u;
}

static int m6brec_ret_publish(m6brec_env *e,
                              const lvmps_recovery_retirement *rec)
{
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    wr.struct_size = (uint32_t)sizeof(wr);
    err = lvmps_recovery_retirement_publish(e->sops, e->store, rec, &wr, &d);
    if (err != LV_OK) {
        printf("retirement publish failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    m6brec_commit_take(e, &wr);
    return 1;
}

static int m6brec_ret_source_types(m6brec_env *e, int with_v2,
                                   lv_type_record *v1, lv_type_record *v2)
{
    uint8_t model[1024];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_err err;
    if (m2ty_model("ret", model, sizeof(model), &mlen, &mhash) != LV_OK) {
        return 0;
    }
    err = m2ty_add_versioned_pair(&e->ts, M6BREC_RET_TYPE, M6BREC_RET_TAG,
                                  "ret", 1u, M6BREC_RET_CK_V1_HASH, NULL, model,
                                  mlen, mhash, m1ty_check_legal, NULL, v1);
    if (err != LV_OK) {
        printf("source type v1 failed: %u\n", (unsigned)err);
        return 0;
    }
    if (with_v2 != 0) {
        err = m2ty_add_versioned_pair(&e->ts, M6BREC_RET_TYPE, M6BREC_RET_TAG,
                                      "ret", 2u, M6BREC_RET_CK_V2_HASH, NULL,
                                      model, mlen, mhash, m1ty_check_legal,
                                      NULL, v2);
        if (err != LV_OK) {
            printf("source type v2 failed: %u\n", (unsigned)err);
            return 0;
        }
    }
    return 1;
}

static int m6brec_ret_target_checkers(m6brec_env *e, int with_v2)
{
    lv_checker_record ck;
    lv_err err;
    memset(&ck, 0, sizeof(ck));
    err = m2ty_register_checker(&e->tgt, "user.m2ty.checker.ret.v1", 1u,
                                M6BREC_RET_TYPE, 1u, M6BREC_RET_CK_V1_HASH,
                                m1ty_check_legal, NULL, &ck);
    if (err != LV_OK) {
        printf("target checker v1 failed: %u\n", (unsigned)err);
        return 0;
    }
    if (with_v2 != 0) {
        err = m2ty_register_checker(&e->tgt, "user.m2ty.checker.ret.v2", 2u,
                                    M6BREC_RET_TYPE, 2u, M6BREC_RET_CK_V2_HASH,
                                    m1ty_check_legal, NULL, &ck);
        if (err != LV_OK) {
            printf("target checker v2 failed: %u\n", (unsigned)err);
            return 0;
        }
    }
    return 1;
}

static lv_err m6brec_verify_pin(m6brec_env *e, uint64_t type_version,
                                uint64_t content_hash, lv_diag *diag)
{
    lv_type_pin pin;
    lv_type_record trec;
    memset(&pin, 0, sizeof(pin));
    memset(&trec, 0, sizeof(trec));
    pin.struct_size = (uint32_t)sizeof(pin);
    pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin.type_id = M6BREC_RET_TYPE;
    pin.type_version = type_version;
    pin.content_hash = content_hash;
    trec.struct_size = (uint32_t)sizeof(trec);
    return e->tgt.ts->verify_type_pin(e->tgt.ts->ctx, &pin, &trec, diag);
}

static int t_retired_type_superseded(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_type_record v1;
    lv_type_record v2;
    lvmps_recovery_retirement rec;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_diag d;
    lv_err err;

    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    if (!m6brec_start(&e, "retiretype", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_ret_source_types(&e, 1, &v1, &v2) ||
        !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_ret_type_record(&rec, 1u, v1.content_hash);
    if (!m6brec_ret_publish(&e, &rec) || !m6brec_put_default_bindings(&e) ||
        !m6brec_ret_target_checkers(&e, 1) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_run_ret(&e, &req, &rep);
    m6brec_check(tc, "retire type: superseded v1 tombstoned after import -> COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                 "err=%u state=%u detail=%s loc=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail,
                 e.diag.location == NULL ? "" : e.diag.location);
    memset(&d, 0, sizeof(d));
    err = m6brec_verify_pin(&e, 1u, v1.content_hash, &d);
    m6brec_check(tc, "retire type: retired v1 pin rejected (retire.retired)",
                 err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE &&
                 d.detail != NULL && strcmp(d.detail, M6BREC_DETAIL_RETIRED) == 0,
                 "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)d.reason,
                 d.detail == NULL ? "" : d.detail);
    memset(&d, 0, sizeof(d));
    err = m6brec_verify_pin(&e, 2u, v2.content_hash, &d);
    m6brec_check(tc, "retire type: current v2 pin still valid", err == LV_OK,
                 "err=%u detail=%s", (unsigned)err,
                 d.detail == NULL ? "" : d.detail);
    /* Re-registration of the retired pair is rejected (never resurrected). */
    {
        uint8_t model[1024];
        size_t mlen = 0u;
        uint64_t mhash = 0u;
        lv_type_record again;
        memset(&again, 0, sizeof(again));
        if (m2ty_model("ret", model, sizeof(model), &mlen, &mhash) == LV_OK) {
            err = m2ty_add_versioned_pair(&e.tgt, M6BREC_RET_TYPE,
                                          M6BREC_RET_TAG, "ret", 1u,
                                          M6BREC_RET_CK_V1_HASH, NULL, model,
                                          mlen, mhash, m1ty_check_legal, NULL,
                                          &again);
            m6brec_check(tc, "retire type: re-registration rejected retire.retired",
                         err == LV_E_OUT_OF_SCOPE &&
                         e.tgt.diag.detail != NULL &&
                         strcmp(e.tgt.diag.detail, M6BREC_DETAIL_RETIRED) == 0,
                         "err=%u detail=%s", (unsigned)err,
                         e.tgt.diag.detail == NULL ? "" : e.tgt.diag.detail);
        } else {
            m6brec_check(tc, "retire type: model", 0, "model failed");
        }
    }
    m6brec_stop(&e);
    return 1;
}

static int t_retired_checker(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_type_record v1;
    lv_type_record v2;
    lvmps_recovery_retirement rec;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_diag d;
    lv_err err;

    memset(&v1, 0, sizeof(v1));
    memset(&v2, 0, sizeof(v2));
    if (!m6brec_start(&e, "retireck", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_ret_source_types(&e, 1, &v1, &v2) ||
        !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_ret_type_record(&rec, 1u, v1.content_hash);
    if (!m6brec_ret_publish(&e, &rec)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_ret_checker_record(&rec, 1u, M6BREC_RET_CK_V1_HASH);
    if (!m6brec_ret_publish(&e, &rec) || !m6brec_put_default_bindings(&e) ||
        !m6brec_ret_target_checkers(&e, 1) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_run_ret(&e, &req, &rep);
    m6brec_check(tc, "retire checker: type then checker tombstoned -> COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    memset(&d, 0, sizeof(d));
    err = m6brec_verify_pin(&e, 1u, v1.content_hash, &d);
    m6brec_check(tc, "retire checker: retired type v1 pin rejected",
                 err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_OUT_OF_SCOPE,
                 "err=%u reason=%u detail=%s", (unsigned)err, (unsigned)d.reason,
                 d.detail == NULL ? "" : d.detail);
    {
        lv_checker_record ck;
        memset(&ck, 0, sizeof(ck));
        err = m2ty_register_checker(&e.tgt, "user.m2ty.checker.ret.v1", 1u,
                                    M6BREC_RET_TYPE, 1u, M6BREC_RET_CK_V1_HASH,
                                    m1ty_check_legal, NULL, &ck);
        m6brec_check(tc, "retire checker: re-registration rejected retire.retired",
                     err == LV_E_OUT_OF_SCOPE &&
                     e.tgt.diag.detail != NULL &&
                     strcmp(e.tgt.diag.detail, M6BREC_DETAIL_RETIRED) == 0,
                     "err=%u detail=%s", (unsigned)err,
                     e.tgt.diag.detail == NULL ? "" : e.tgt.diag.detail);
    }
    m6brec_stop(&e);
    return 1;
}

static int t_retired_current_conflict(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_type_record v1;
    lvmps_recovery_retirement rec;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_diag d;
    lv_err err;

    memset(&v1, 0, sizeof(v1));
    if (!m6brec_start(&e, "retirecur", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_ret_source_types(&e, 0, &v1, &v1) ||
        !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    /* Snapshot still marks v1 current while a retirement record exists. */
    m6brec_ret_type_record(&rec, 1u, v1.content_hash);
    if (!m6brec_ret_publish(&e, &rec) || !m6brec_put_default_bindings(&e) ||
        !m6brec_ret_target_checkers(&e, 0) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_run_ret(&e, &req, &rep);
    m6brec_check(tc, "retire current conflict: fail closed recovery.type_binding",
                 err == LV_E_TYPE_MISMATCH &&
                 m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_RECOVERY_DETAIL_TYPE_BINDING) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    /* Not silently tombstoned: the imported current version is still visible
     * as imported (recovery refused to choose between snapshot and record). */
    memset(&d, 0, sizeof(d));
    err = m6brec_verify_pin(&e, 1u, v1.content_hash, &d);
    m6brec_check(tc, "retire current conflict: no silent tombstone applied",
                 err == LV_OK, "err=%u detail=%s", (unsigned)err,
                 d.detail == NULL ? "" : d.detail);
    m6brec_stop(&e);
    return 1;
}

int main(void)
{
    m6brec_result tc;
    memset(&tc, 0, sizeof(tc));
    (void)t_retired_type_superseded(&tc);
    (void)t_retired_checker(&tc);
    (void)t_retired_current_conflict(&tc);
    return m6brec_finish(&tc, "m6b_recovery_retire");
}

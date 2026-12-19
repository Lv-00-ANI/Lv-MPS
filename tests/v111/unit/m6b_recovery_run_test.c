/* M6b.B recovery unit test: run() core paths on a real store (structure git
 * repo + journal + cache) and a real sealed type system.
 *
 * Covers: crash rebuild COMPLETE with ALIVE instance (+ reopen persistence),
 * normal migration cache match/mismatch/missing vs crash rebuild (cache never
 * authority), AT0/durability refusal, precondition, missing AUTH binding /
 * restored same binding, missing/mismatched TYPE_BINDING, mode restricted vs
 * restored, instance ALIVE/UNVERIFIABLE/registration missing/mismatch,
 * snapshot re-export mismatch isolation, history violation, torn ledger tail.
 */
#include "unit/m6b_recovery_test_util.h"

static uint64_t m6brec_cache_digest(const uint8_t *p, size_t n)
{
    return lvmps_fnv1a64(p, n);
}

static void m6brec_cache_key(lv_cache_key *key, uint64_t type_id,
                             uint64_t type_version, uint64_t created_by,
                             const uint8_t *payload, size_t len)
{
    memset(key, 0, sizeof(*key));
    key->struct_size = (uint32_t)sizeof(*key);
    key->representation_version = LVMPS_CACHE_REPRESENTATION_V1;
    key->type_id = type_id;
    key->type_version = type_version;
    key->content_hash = UINT64_C(0xABCDEF01);
    key->cache_digest = m6brec_cache_digest(payload, len);
    key->created_by = created_by;
}

static int m6brec_put_cache(m6brec_env *e, const lv_cache_key *key,
                            const uint8_t *data, size_t len)
{
    lv_store_cache_put put;
    lv_store_write_result wr;
    lv_diag d;
    lv_err err;
    memset(&put, 0, sizeof(put));
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    put.struct_size = (uint32_t)sizeof(put);
    put.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    put.key = *key;
    put.payload.ptr = data;
    put.payload.len = len;
    wr.struct_size = (uint32_t)sizeof(wr);
    err = e->sops->cache_put(e->store, &put, &wr, &d);
    if (err != LV_OK) {
        printf("cache_put failed: %u %s\n", (unsigned)err,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    return 1;
}

static lv_err m6brec_run(m6brec_env *e, const lv_recovery_request *req,
                         lv_recovery_report *rep)
{
    memset(rep, 0, sizeof(*rep));
    rep->struct_size = (uint32_t)sizeof(*rep);
    memset(&e->diag, 0, sizeof(e->diag));
    return lvmps_recovery_ops_v1()->run(e->rec, req, rep, &e->diag);
}

static int t_crash_complete_and_reopen(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_instance inst;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;
    uint32_t count = 0u;
    lv_pending_item items[4];
    lv_reconcile_finding findings[4];
    int ok = 1;

    memset(&inst, 0, sizeof(inst));
    if (!m6brec_start(&e, "crash", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e)) {
        m6brec_stop(&e);
        return 0;
    }
    inst.struct_size = (uint32_t)sizeof(inst);
    inst.cell = (lv_cell_id){M6BREC_REALM, 0x201u, 1u};
    inst.instance_generation = 1u;
    inst.state = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
    inst.image_commit = "0123456789abcdef0123456789abcdef01234567";
    inst.image_ref = 1u;
    inst.registration_name = "inst.alive";
    if (!m6brec_publish_registration(&e, &inst, inst.image_commit, NULL, 0u)) {
        m6brec_stop(&e);
        return 0;
    }
    if (m6brec_open_rec(&e) != LV_OK) {
        printf("open recovery failed: %s\n",
               e.diag.detail == NULL ? "" : e.diag.detail);
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.instances = &inst;
    req.instance_count = 1u;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "crash: run returns LV_OK", err == LV_OK,
                 "err=%u detail=%s state=%u diffkind=%u diffoff=%llu",
                 (unsigned)err, e.diag.detail == NULL ? "" : e.diag.detail,
                 rep.state, rep.first_diff_kind,
                 (unsigned long long)rep.first_diff_offset);
    m6brec_check(tc, "crash: state COMPLETE", rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                 "state=%u", rep.state);
    m6brec_check(tc, "crash: alive instance", rep.alive_instances == 1u &&
                 rep.blocked_instances == 0u && rep.rebuilt_instances == 0u,
                 "alive=%u blocked=%u", rep.alive_instances, rep.blocked_instances);
    m6brec_check(tc, "crash: no pending/residual/skipped/refused",
                 rep.pending == 0u && rep.residual == 0u && rep.skipped == 0u &&
                 rep.refused == 0u, "p=%u r=%u s=%u f=%u", rep.pending,
                 rep.residual, rep.skipped, rep.refused);
    m6brec_check(tc, "crash: auth explicit default restored",
                 rep.binding_auth_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 rep.auth_explicit_default == 1u && rep.auth_user_plugin == 0u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_AUTH_EXPLICIT_DEFAULT) != 0u,
                 "auth_state=%u explicit=%u", rep.binding_auth_state,
                 rep.auth_explicit_default);
    m6brec_check(tc, "crash: disposal absent -> default recorded",
                 rep.binding_disposal_state == (uint32_t)LV_BINDING_STATE_ABSENT &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION) != 0u,
                 "disp_state=%u flags=%x", rep.binding_disposal_state, rep.flags);
    m6brec_check(tc, "crash: mode grant restored (no upgrade)",
                 rep.binding_mode_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 rep.mode_grants_restored == 1u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED) == 0u,
                 "mode=%u restored=%u", rep.binding_mode_state,
                 rep.mode_grants_restored);
    m6brec_check(tc, "crash: type binding verified",
                 rep.binding_type_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
                 rep.type_bindings_verified == 1u, "type=%u verified=%u",
                 rep.binding_type_state, rep.type_bindings_verified);
    m6brec_check(tc, "crash: NO_TASK_AUTH_GRANTED + snapshot/commit",
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_NO_TASK_AUTH_GRANTED) != 0u &&
                 rep.snapshot_generation == gen && rep.snapshot_hash == hash &&
                 strcmp(rep.structure_commit.hex, e.commit) == 0 &&
                 rep.ledger_sequence > 0u && rep.evidence.len > 0u &&
                 rep.evidence.digest != 0u,
                 "seq=%llu evlen=%zu gen=%llu/%llu hash=%llx/%llx commit=%s/%s dig=%llx flags=%x",
                 (unsigned long long)rep.ledger_sequence, rep.evidence.len,
                 (unsigned long long)rep.snapshot_generation, (unsigned long long)gen,
                 (unsigned long long)rep.snapshot_hash, (unsigned long long)hash,
                 rep.structure_commit.hex, e.commit,
                 (unsigned long long)rep.evidence.digest, rep.flags);
    m6brec_check(tc, "crash: list_pending/list_reconcile empty",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, NULL, 0u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 0u &&
                 lvmps_recovery_ops_v1()->list_reconcile(e.rec, NULL, 0u, &count,
                                                         &e.diag) == LV_OK &&
                 count == 0u, "count=%u", count);

    /* Idempotent second run on the same registry/anchor. */
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "crash: second run COMPLETE", err == LV_OK &&
                 rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                 "err=%u state=%u", (unsigned)err, rep.state);

    /* Reopen store (new process simulation) and recover again: the ledger and
     * report reload from the journal; no state is fabricated. */
    m6brec_close_rec(&e);
    if (!m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE)) {
        ok = 0;
    }
    if (ok && m6brec_open_rec(&e) != LV_OK) {
        ok = 0;
    }
    if (ok) {
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "crash: reopened store run COMPLETE",
                     err == LV_OK &&
                     rep.state == (uint32_t)LV_RECOVERY_COMPLETE,
                     "err=%u state=%u", (unsigned)err, rep.state);
    } else {
        m6brec_check(tc, "crash: reopen store/recovery", 0, "reopen failed");
    }
    m6brec_check(tc, "crash: list_pending cap semantics",
                 lvmps_recovery_ops_v1()->list_pending(e.rec, items, 4u, &count,
                                                       &e.diag) == LV_OK &&
                 count == 0u, "count=%u", count);
    (void)findings;
    m6brec_stop(&e);
    return ok;
}

static int t_modes_and_history(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;
    int ok = 1;

    if (!m6brec_start(&e, "modes", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    /* No bindings at all: AUTH missing fails closed; disposal/mode default. */
    if (m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "no auth: fail closed AUTH_MISSING",
                 err == LV_E_NOT_READY && rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                                LVMPS_RECOVERY_DETAIL_AUTH_BINDING) &&
                 rep.binding_auth_state == (uint32_t)LV_BINDING_STATE_ABSENT &&
                 rep.auth_explicit_default == 0u,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_check(tc, "no auth: default disposition + restricted mode recorded",
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_DEFAULT_DISPOSITION) != 0u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_MODE_RESTRICTED) != 0u &&
                 rep.binding_mode_state == (uint32_t)LV_BINDING_STATE_ABSENT &&
                 rep.mode_grants_restored == 0u,
                 "flags=%x mode=%u", rep.flags, rep.binding_mode_state);

    /* Precondition: old writers not fenced -> refuse, zero state change. */
    {
        uint64_t seq_before = 0u;
        uint32_t dummy = 0u;
        (void)lvmps_recovery_ops_v1()->list_pending(e.rec, NULL, 0u, &dummy,
                                                    &e.diag);
        req.new_control_generation = req.old_control_generation;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "precondition: writers_not_isolated",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                    LVMPS_RECOVERY_DETAIL_WRITERS_NOT_ISOLATED) &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
        (void)seq_before;
    }
    /* Precondition: no isolation evidence. */
    req.new_control_generation = 2u;
    req.isolation_ref = NULL;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "precondition: empty isolation evidence refused",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                LVMPS_RECOVERY_DETAIL_WRITERS_NOT_ISOLATED),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    req.isolation_ref = "fence:test";

    /* AT0 (non-persistent) and AT3 (journal cannot) are refused. */
    req.required_durability = 0u;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "durability: AT0 refused, not complete",
                 err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    req.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "durability: AT3 refused", err == LV_E_OUT_OF_SCOPE &&
                 m6brec_diag_is(&e.diag, LV_E_OUT_OF_SCOPE,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_STORE_DETAIL_DURABILITY),
                 "err=%u detail=%s", (unsigned)err,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    req.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;

    /* History: unknown previous commit -> history violation. */
    {
        lv_recovery_anchor ha;
        m6brec_request_init(&req, &e, &ha, gen, hash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        ha.previous_commit = "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef";
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "history: bad previous commit -> recovery.history",
                     err == LV_E_TYPE_MISMATCH &&
                     m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_VERSION_MISMATCH,
                                    LVMPS_RECOVERY_DETAIL_HISTORY) &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
    }
    m6brec_stop(&e);
    return ok;
}

static int t_materials(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_material mat;
    lv_cache_key key;
    static const uint8_t cached[4] = {'a', 'b', 'c', 'd'};
    static const uint8_t rebuilt_ok[4] = {'a', 'b', 'c', 'd'};
    static const uint8_t rebuilt_bad[4] = {'a', 'x', 'c', 'd'};
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;

    if (!m6brec_start(&e, "materials", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_NORMAL_MIGRATION,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    memset(&mat, 0, sizeof(mat));
    mat.struct_size = (uint32_t)sizeof(mat);
    m6brec_cache_key(&key, UINT64_C(0x1001), 1u, 1u, cached, sizeof(cached));
    mat.key = key;
    mat.rebuilt_bytes.ptr = rebuilt_ok;
    mat.rebuilt_bytes.len = sizeof(rebuilt_ok);
    req.materials = &mat;
    req.material_count = 1u;

    /* Normal migration without cache: withdraw (cache_required). */
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "normal: missing cache -> cache_required BLOCKED",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 rep.cache_missing == 1u && rep.cache_checked == 0u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) == 0u,
                 "err=%u state=%u missing=%u", (unsigned)err, rep.state,
                 rep.cache_missing);
    /* Normal migration with zero materials: cannot verify -> withdraw. */
    {
        lv_recovery_request r2 = req;
        r2.materials = NULL;
        r2.material_count = 0u;
        err = m6brec_run(&e, &r2, &rep);
        m6brec_check(tc, "normal: zero materials -> cache_required",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_RECOVERY_DETAIL_CACHE_REQUIRED),
                     "err=%u detail=%s", (unsigned)err,
                     e.diag.detail == NULL ? "" : e.diag.detail);
    }
    if (!m6brec_put_cache(&e, &key, cached, sizeof(cached))) {
        m6brec_stop(&e);
        return 0;
    }
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "normal: matching cache -> COMPLETE",
                 err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                 rep.cache_checked == 1u && rep.cache_matched == 1u &&
                 rep.material_checked == 1u &&
                 (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) != 0u,
                 "err=%u state=%u checked=%u matched=%u", (unsigned)err,
                 rep.state, rep.cache_checked, rep.cache_matched);
    /* Normal migration: rebuilt bytes differ -> isolate + first diff. */
    mat.rebuilt_bytes.ptr = rebuilt_bad;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "normal: mismatch -> ISOLATED cache_mismatch first diff 1",
                 err == LV_E_TYPE_MISMATCH &&
                 m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_RECOVERY_DETAIL_CACHE_MISMATCH) &&
                 rep.state == (uint32_t)LV_RECOVERY_ISOLATED &&
                 rep.first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_MATERIAL &&
                 rep.first_diff_offset == 1u && rep.cache_mismatched == 1u &&
                 rep.material_mismatched == 1u,
                 "err=%u state=%u kind=%u off=%llu", (unsigned)err, rep.state,
                 rep.first_diff_kind, (unsigned long long)rep.first_diff_offset);

    /* Crash rebuild: cache is not authority; missing entry is reported
     * cache_missing (never "compared"), and the rebuild is COMPLETE. */
    {
        lv_cache_key key2;
        m6brec_cache_key(&key2, UINT64_C(0x1001), 1u, 2u, cached,
                         sizeof(cached));
        mat.key = key2;
        mat.rebuilt_bytes.ptr = rebuilt_ok;
        req.mode = (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "crash: missing cache -> cache_missing, COMPLETE",
                     err == LV_OK &&
                     rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                     rep.cache_missing == 1u && rep.cache_checked == 0u &&
                     (rep.flags & LV_RECOVERY_REPORT_FLAG_CACHE_CHECKED) == 0u,
                     "err=%u state=%u missing=%u checked=%u", (unsigned)err,
                     rep.state, rep.cache_missing, rep.cache_checked);
        /* Crash rebuild: existing cache differs -> isolate + material_mismatch. */
        if (!m6brec_put_cache(&e, &key2, cached, sizeof(cached))) {
            m6brec_stop(&e);
            return 0;
        }
        mat.rebuilt_bytes.ptr = rebuilt_bad;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "crash: mismatch -> ISOLATED material_mismatch",
                     err == LV_E_TYPE_MISMATCH &&
                     m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_RECOVERY_DETAIL_MATERIAL_MISMATCH) &&
                     rep.state == (uint32_t)LV_RECOVERY_ISOLATED &&
                     rep.first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_MATERIAL &&
                     rep.first_diff_offset == 1u,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
    }
    m6brec_stop(&e);
    return 1;
}

static int t_type_binding_and_instances(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_recovery_instance inst;
    lv_binding_record brec;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;
    int ok = 1;

    memset(&inst, 0, sizeof(inst));
    if (!m6brec_start(&e, "typebind", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_auth_default_record(&e.domain, &brec);
    if (!m6brec_put_binding(&e, &brec)) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_mode_grant_record(&e.domain, &brec);
    if (!m6brec_put_binding(&e, &brec)) {
        m6brec_stop(&e);
        return 0;
    }
    if (m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    /* TYPE_BINDING missing. */
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "type binding missing -> type_binding BLOCKED",
                 err == LV_E_NOT_READY &&
                 m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                LV_REASON_MISSING_COVERAGE,
                                LVMPS_RECOVERY_DETAIL_TYPE_BINDING) &&
                 rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                 rep.binding_type_state == (uint32_t)LV_BINDING_STATE_ABSENT,
                 "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    /* Mismatched pin (generation 1, bad content hash): anchor 1 blocks. */
    if (m6brec_type_binding_record(&e, &e.domain, &brec) != LV_OK) {
        ok = 0;
    } else {
        brec.u.type.type_content_hash ^= UINT64_C(0x1);
        brec.content_hash = lvmps_binding_content_hash(&brec);
        if (!m6brec_put_binding(&e, &brec)) {
            ok = 0;
        }
    }
    if (ok) {
        char bad_anchor[80];
        lv_recovery_anchor bad;
        (void)snprintf(bad_anchor, sizeof(bad_anchor), "%s", e.commit);
        m6brec_request_init(&req, &e, &bad, gen, hash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        bad.structure_commit = bad_anchor;
        bad.previous_commit = NULL;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "type binding mismatched pin -> type_binding",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_RECOVERY_DETAIL_TYPE_BINDING) &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
    }
    /* Correct generation 2 binding restores usability. */
    if (ok) {
        if (m6brec_type_binding_record(&e, &e.domain, &brec) == LV_OK) {
            brec.record_generation = 2u;
            brec.content_hash = lvmps_binding_content_hash(&brec);
            if (!m6brec_put_binding(&e, &brec)) {
                ok = 0;
            }
        } else {
            ok = 0;
        }
    }
    if (ok) {
        m6brec_request_init(&req, &e, &anchor, gen, hash,
                            (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                            (uint32_t)LV_AT1_ATOMIC_REPLACE);
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "type binding gen2 anchor -> COMPLETE",
                     err == LV_OK && rep.state == (uint32_t)LV_RECOVERY_COMPLETE &&
                     rep.type_bindings_verified == 1u,
                     "err=%u state=%u verified=%u", (unsigned)err, rep.state,
                     rep.type_bindings_verified);
    }
    /* Instance registration states. */
    inst.struct_size = (uint32_t)sizeof(inst);
    inst.cell = (lv_cell_id){M6BREC_REALM, 0x301u, 1u};
    inst.instance_generation = 1u;
    inst.image_commit = "1234567890abcdef1234567890abcdef12345678";
    inst.image_ref = 2u;
    inst.state = (uint32_t)LV_RECOVERY_INSTANCE_UNVERIFIABLE;
    inst.registration_name = "inst.unver";
    if (m6brec_publish_registration(&e, &inst, inst.image_commit, NULL, 0u)) {
        req.instances = &inst;
        req.instance_count = 1u;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "UNVERIFIABLE -> BLOCKED, no exclusive rights",
                     err == LV_E_NOT_READY &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED &&
                     rep.unverifiable_instances == 1u &&
                     rep.blocked_instances == 1u && rep.alive_instances == 0u,
                     "err=%u state=%u unver=%u blocked=%u", (unsigned)err,
                     rep.state, rep.unverifiable_instances,
                     rep.blocked_instances);
        /* A missing registration object blocks. */
        inst.registration_name = "inst.missing";
        inst.registration_digest.algorithm = LVMPS_DIGEST_SHA256;
        inst.registration_digest.bytes[0] = 1u;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "registration missing -> registration_missing",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                    LV_REASON_MISSING_COVERAGE,
                                    LVMPS_RECOVERY_DETAIL_REGISTRATION_MISSING) &&
                     rep.blocked_instances == 1u,
                     "err=%u detail=%s", (unsigned)err,
                     e.diag.detail == NULL ? "" : e.diag.detail);
        /* Digest mismatch blocks. */
        inst.registration_name = "inst.unver";
        inst.state = (uint32_t)LV_RECOVERY_INSTANCE_ALIVE;
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "registration digest mismatch -> registration_mismatch",
                     err == LV_E_TYPE_MISMATCH &&
                     m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_RECOVERY_DETAIL_REGISTRATION_MISMATCH) &&
                     rep.blocked_instances == 1u,
                     "err=%u detail=%s", (unsigned)err,
                     e.diag.detail == NULL ? "" : e.diag.detail);
        req.instances = NULL;
        req.instance_count = 0u;
    } else {
        m6brec_check(tc, "publish unverifiable instance", 0, "publish failed");
    }
    if (!ok) {
        m6brec_check(tc, "type binding setup", 0, "setup failed");
    }
    m6brec_stop(&e);
    return ok;
}

static int t_snapshot_isolated(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint8_t model[1024];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record trec;
    lv_err err;

    memset(&trec, 0, sizeof(trec));
    if (!m6brec_start(&e, "snapiso", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 0;
    }
    /* Target registry already has a user type not present in the anchor
     * snapshot: import cannot remove it, so re-export differs -> ISOLATED. */
    if (m2ty_model("extra", model, sizeof(model), &mlen, &mhash) != LV_OK ||
        m2ty_add_versioned_pair(&e.tgt, UINT64_C(0x9001), UINT64_C(0x9001),
                                "extra", 1u, UINT64_C(0x9001), NULL, model, mlen,
                                mhash, m1ty_check_legal, NULL, &trec) != LV_OK) {
        m6brec_check(tc, "snapshot isolated setup", 0, "target user type failed");
        m6brec_stop(&e);
        return 0;
    }
    if (!m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "snapshot re-export differs -> ISOLATED snapshot_mismatch",
                 err == LV_E_TYPE_MISMATCH &&
                 m6brec_diag_is(&e.diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH,
                                LVMPS_RECOVERY_DETAIL_SNAPSHOT_MISMATCH) &&
                 rep.state == (uint32_t)LV_RECOVERY_ISOLATED &&
                 rep.first_diff_kind == (uint32_t)LV_RECOVERY_DIFF_SNAPSHOT &&
                 rep.first_diff_offset > 0u,
                 "err=%u state=%u kind=%u off=%llu detail=%s", (unsigned)err,
                 rep.state, rep.first_diff_kind,
                 (unsigned long long)rep.first_diff_offset,
                 e.diag.detail == NULL ? "" : e.diag.detail);
    m6brec_stop(&e);
    return 1;
}

static int t_torn_tail(m6brec_result *tc)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint8_t garbage[5] = {0xde, 0xad, 0xbe, 0xef, 0x01};
    lv_err err;
    uint32_t count = 0u;
    int ok = 1;

    memset(&in, 0, sizeof(in));
    if (!m6brec_start(&e, "torn", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) ||
        !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 0;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    in.struct_size = (uint32_t)sizeof(in);
    in.op.issuance_domain = M6BREC_REALM;
    in.op.boot_generation = 1u;
    in.op.sequence = 77u;
    in.task = e.domain;
    in.execution_generation = 1u;
    in.scope = "scope.torn";
    in.target_ref = "res.torn";
    in.disposition_ref = "disposition:torn";
    in.responsible = "old.owner";
    req.pending = &in;
    req.pending_count = 1u;
    err = m6brec_run(&e, &req, &rep);
    m6brec_check(tc, "torn: first run INCOMPLETE (skipped)",
                 err == LV_E_NOT_READY && rep.pending == 1u &&
                 rep.skipped == 1u, "err=%u pending=%u skipped=%u", (unsigned)err,
                 rep.pending, rep.skipped);
    m6brec_close_rec(&e);
    if (!m6brec_reopen_store(&e, (uint32_t)LV_AT2_MULTI_FILE)) {
        ok = 0;
    }
    if (ok && m6brec_append_journal_garbage(e.root, garbage, sizeof(garbage)) == 0) {
        ok = 0;
    }
    if (ok && m6brec_open_rec(&e) != LV_OK) {
        printf("reopen after garbage failed: %s\n",
               e.diag.detail == NULL ? "" : e.diag.detail);
        ok = 0;
    }
    if (ok) {
        err = m6brec_run(&e, &req, &rep);
        m6brec_check(tc, "torn: run fails closed, not COMPLETE",
                     err == LV_E_NOT_READY &&
                     m6brec_diag_is(&e.diag, LV_E_NOT_READY,
                                    LV_REASON_UNKNOWN_OUTCOME,
                                    LVMPS_RECOVERY_DETAIL_PENDING) &&
                     rep.state == (uint32_t)LV_RECOVERY_BLOCKED,
                     "err=%u state=%u detail=%s", (unsigned)err, rep.state,
                     e.diag.detail == NULL ? "" : e.diag.detail);
        m6brec_check(tc, "torn: prior ledger still observable",
                     lvmps_recovery_ops_v1()->list_pending(e.rec, NULL, 0u,
                                                           &count, &e.diag) ==
                             LV_E_ARENA_FULL &&
                     count == 1u, "count=%u", count);
    } else {
        m6brec_check(tc, "torn: store/reopen", 0, "reopen failed");
    }
    m6brec_stop(&e);
    return ok;
}

int main(void)
{
    m6brec_result tc;
    memset(&tc, 0, sizeof(tc));
    (void)t_crash_complete_and_reopen(&tc);
    (void)t_modes_and_history(&tc);
    (void)t_materials(&tc);
    (void)t_type_binding_and_instances(&tc);
    (void)t_snapshot_isolated(&tc);
    (void)t_torn_tail(&tc);
    return m6brec_finish(&tc, "m6b_recovery_run");
}

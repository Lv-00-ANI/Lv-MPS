/* M2 type-system unit test: canonical snapshot export/import, merge/current
 * rules, generation, TypePin, CIC re-judgement and tamper rejection.
 *
 * Uses the real type system/base/CIC decider/gate through public operations;
 * snapshot bytes are inspected independently (header layout, FNV hashes,
 * canonical ordering) and tampering recomputes header hashes so record,
 * closure, root, base and conflict validation are exercised (not only hash
 * checks). */
#include "unit/m2_type_test_util.h"

#define SNAP_TAG_NAME "snap"
#define SNAP_TYPE_ID UINT64_C(0x4201)
#define SNAP_TAG 0x4201u
#define SNAP_CK_HASH_V1 UINT64_C(0x1111222233334444)
#define SNAP_CK_HASH_V2 UINT64_C(0x5555666677778888)

static lv_err bad_decide(void *ctx, const lv_judge_request *request,
                         lv_verdict *out)
{
    (void)ctx;
    (void)request;
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_PROBLEM;
    out->status = LV_OK;
    out->reason = LV_REASON_TYPE_MISMATCH;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_NONE;
    out->diag.status = LV_OK;
    out->diag.reason = LV_REASON_TYPE_MISMATCH;
    return LV_OK;
}

static lv_err reg_ck(m1ty_env *e, uint32_t version, uint64_t ck_hash,
                     const char *tag_name,
                     lv_err (*check)(void *, const lv_checker_query *,
                                     lv_verdict *),
                     lv_checker_record *rec)
{
    char cid[96];
    (void)snprintf(cid, sizeof(cid), "user.m2ty.checker.%s.v%u", tag_name,
                   version);
    return m2ty_register_checker(e, cid, version, SNAP_TYPE_ID,
                                 (uint64_t)version, ck_hash, check, NULL, rec);
}

static int rec_eq(const lv_type_record *a, const lv_type_record *b)
{
    return a->type_id == b->type_id && a->type_version == b->type_version &&
           a->content_hash == b->content_hash &&
           a->origin == b->origin && a->flags == b->flags &&
           a->handle_type_tag == b->handle_type_tag &&
           strcmp(a->type_id_name, b->type_id_name) == 0 &&
           a->model.len == b->model.len &&
           memcmp(a->model.bytes, b->model.bytes, a->model.len) == 0 &&
           a->model.content_hash == b->model.content_hash &&
           a->checker.content_hash == b->checker.content_hash &&
           a->checker.checker_version == b->checker.checker_version &&
           strcmp(a->checker.checker_id, b->checker.checker_id) == 0 &&
           a->ownership.dimensions == b->ownership.dimensions &&
           a->ownership.dim_decl_count == b->ownership.dim_decl_count &&
           a->ownership.action_rule_count == b->ownership.action_rule_count &&
           a->ownership.effect_attribution_rules != NULL &&
           b->ownership.effect_attribution_rules != NULL &&
           strcmp(a->ownership.effect_attribution_rules,
                  b->ownership.effect_attribution_rules) == 0 &&
           a->composition.member_count == b->composition.member_count &&
           a->composition.members[0].type_id ==
               b->composition.members[0].type_id;
}

/* Register checkers v1 (legal) and v2 (legal) without types. */
static lv_err setup_checkers(m1ty_env *e)
{
    lv_checker_record ck;
    lv_err err;
    err = reg_ck(e, 1u, SNAP_CK_HASH_V1, SNAP_TAG_NAME, m1ty_check_legal, &ck);
    if (err != LV_OK) {
        return err;
    }
    return reg_ck(e, 2u, SNAP_CK_HASH_V2, SNAP_TAG_NAME, m1ty_check_legal, &ck);
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e1;
    m1ty_env e2;
    m1ty_env e3;
    m1ty_env e4;
    m1ty_env e5;
    m1ty_env e6;
    m1ty_env e8;
    m1ty_env e9;
    m1ty_env e10;
    m1ty_env e11;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    uint8_t *base_snap = NULL;
    size_t base_len = 0u;
    uint8_t *snap1 = NULL;
    size_t snap1_len = 0u;
    uint8_t *snap2 = NULL;
    size_t snap2_len = 0u;
    uint8_t *snap9 = NULL;
    size_t snap9_len = 0u;
    lv_type_snapshot_info info;
    lv_type_record v1_rec;
    lv_type_record v2_rec;
    lv_err err;
    int ok;
    uint32_t i;

    memset(&tc, 0, sizeof(tc));
    memset(&info, 0, sizeof(info));
    memset(&v1_rec, 0, sizeof(v1_rec));
    memset(&v2_rec, 0, sizeof(v2_rec));
    memset(&e1, 0, sizeof(e1));
    memset(&e2, 0, sizeof(e2));
    memset(&e3, 0, sizeof(e3));
    memset(&e4, 0, sizeof(e4));
    memset(&e5, 0, sizeof(e5));
    memset(&e6, 0, sizeof(e6));
    memset(&e8, 0, sizeof(e8));
    memset(&e9, 0, sizeof(e9));
    memset(&e10, 0, sizeof(e10));
    memset(&e11, 0, sizeof(e11));

    /* ---------------- A. base-only export, layout, size query -------------- */
    err = m1ty_env_start(&e1, 1, 1);
    m1ty_check(&tc, "e1_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_snapshot_test");
    }
    err = m2ty_model(SNAP_TAG_NAME, model, sizeof(model), &mlen, &mhash);
    m1ty_check(&tc, "model_built", err == LV_OK, "err=%s", lvmps_err_name(err));

    {
        lv_bytes_out out;
        uint8_t poison[8];
        memset(&out, 0, sizeof(out));
        memset(poison, 0xA5, sizeof(poison));
        err = e1.ts->export_snapshot(e1.ts->ctx, &out, &info, &e1.diag);
        m1ty_check(&tc, "size_query_semantics",
                   err == LV_E_ARENA_FULL &&
                       out.len == (size_t)info.payload_len + 64u &&
                       info.format == 1u && info.schema == 1u &&
                       info.type_contract == 1u && info.checker_count == 11u &&
                       info.type_count == 11u && info.current_type_count == 11u &&
                       info.generation == 22u &&
                       M2TY_DETAIL_IS(e1.diag, LVMPS_DETAIL_SNAPSHOT_SIZE),
                   "err=%s len=%zu gen=%llu detail=%s", lvmps_err_name(err),
                   out.len, (unsigned long long)info.generation,
                   e1.diag.detail ? e1.diag.detail : "");
        out.buf = poison;
        out.cap = out.len - 1u;
        out.len = 0u;
        err = e1.ts->export_snapshot(e1.ts->ctx, &out, NULL, &e1.diag);
        ok = err == LV_E_ARENA_FULL &&
             out.len == (size_t)info.payload_len + 64u;
        for (i = 0u; i < 8u; ++i) {
            ok = ok && poison[i] == 0xA5;
        }
        m1ty_check(&tc, "too_small_buffer_zero_write", ok, "err=%s len=%zu",
                   lvmps_err_name(err), out.len);
    }
    err = m2ty_export(&e1, &base_snap, &base_len, &info);
    m1ty_check(&tc, "base_export", err == LV_OK && base_len == 16902u &&
                                      info.generation == 22u,
               "err=%s len=%zu", lvmps_err_name(err), base_len);
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_snapshot_test");
    }
    {
        /* Independent header + layout + deterministic export checks. */
        uint8_t *b2 = NULL;
        size_t b2len = 0u;
        const char *first_ck = "base.checker.cpu";
        size_t name_off;
        m1ty_check(&tc, "container_header_and_hashes",
                   m2ty_verify_container(base_snap, base_len),
                   "independent header/hash verification failed");
        ok = m2ty_get_u32le(base_snap + 64) == 11u &&
             m2ty_get_u32le(base_snap + 68) == (uint32_t)strlen(first_ck) &&
             memcmp(base_snap + 72, first_ck, strlen(first_ck)) == 0;
        m1ty_check(&tc, "canonical_checker_order", ok,
                   "payload does not start with sorted checker id");
        name_off = m2ty_find(base_snap, base_len, "base.memory", 11u, 64u);
        ok = name_off >= 64u && name_off + 11u < base_len &&
             m2ty_get_u64le(base_snap + name_off - 28u) ==
                 (uint64_t)LV_BASE_TYPE_MEMORY &&
             m2ty_get_u64le(base_snap + name_off - 20u) == 1u;
        m1ty_check(&tc, "canonical_type_order_base_id", ok,
                   "base.memory is not the first sorted type record");
        err = m2ty_export(&e1, &b2, &b2len, NULL);
        m1ty_check(&tc, "export_deterministic",
                   err == LV_OK && b2len == base_len &&
                       memcmp(b2, base_snap, base_len) == 0,
                   "err=%s len=%zu", lvmps_err_name(err), b2len);
        free(b2);
    }

    /* ---------------- B. register v1, export snap1, fresh import ----------- */
    err = m2ty_add_versioned_pair(&e1, SNAP_TYPE_ID, SNAP_TAG, SNAP_TAG_NAME,
                                  1u, SNAP_CK_HASH_V1, NULL, model, mlen, mhash,
                                  m1ty_check_legal, NULL, &v1_rec);
    m1ty_check(&tc, "e1_register_v1", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_snapshot_test");
    }
    err = m2ty_export(&e1, &snap1, &snap1_len, &info);
    m1ty_check(&tc, "snap1_export",
               err == LV_OK && info.checker_count == 12u &&
                   info.type_count == 12u && info.current_type_count == 12u &&
                   info.generation == 24u,
               "err=%s chk=%u typ=%u gen=%llu", lvmps_err_name(err),
               info.checker_count, info.type_count,
               (unsigned long long)info.generation);

    {
        lv_type_record rec;
        lv_type_root_info root;
        lv_type_snapshot_import_result res;
        m1ty_task task;
        m1ty_target_obs tobs;
        lv_gate_request req;
        lv_finish_report rep;

        err = m1ty_env_start(&e2, 1, 1);
        m1ty_check(&tc, "e2_start", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        if (err != LV_OK) {
            return m1ty_finish(&tc, "m2_type_snapshot_test");
        }
        /* Missing checker first: must reject before touching anything. */
        {
            lv_type_system_stats sb;
            lv_type_system_stats sa;
            int rej_ok;
            memset(&sb, 0, sizeof(sb));
            sb.struct_size = (uint32_t)sizeof(sb);
            (void)e2.ts->stats(e2.ts->ctx, &sb, &e2.diag);
            err = m2ty_import(&e2, snap1, snap1_len, 0u, &res);
            rej_ok = err == LV_E_TYPE_MISMATCH &&
                     e2.diag.reason == LV_REASON_MISSING_COVERAGE &&
                     M2TY_DETAIL_IS(e2.diag, LVMPS_DETAIL_SNAPSHOT_CHECKER);
            memset(&sa, 0, sizeof(sa));
            sa.struct_size = (uint32_t)sizeof(sa);
            (void)e2.ts->stats(e2.ts->ctx, &sa, &e2.diag);
            m1ty_check(&tc, "import_missing_user_checker_rejected",
                       rej_ok && sa.type_count == sb.type_count &&
                           sa.checker_count == sb.checker_count,
                       "err=%s types=%u/%u", lvmps_err_name(err),
                       sa.type_count, sb.type_count);
        }
        /* Re-provide the user checker path (executable material). */
        {
            lv_checker_record ck;
            err = reg_ck(&e2, 1u, SNAP_CK_HASH_V1, SNAP_TAG_NAME,
                         m1ty_check_legal, &ck);
            m1ty_check(&tc, "e2_reprovide_checker", err == LV_OK, "err=%s",
                       lvmps_err_name(err));
        }
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        err = m2ty_import(&e2, snap1, snap1_len, 0u, &res);
        m1ty_check(&tc, "import_v1_ok",
                   err == LV_OK && res.matched_types == 11u &&
                       res.appended_types == 1u &&
                       res.verified_checkers == 12u &&
                       res.new_current_types == 1u &&
                       res.status_updates == 0u &&
                       res.unchanged_current_types == 11u &&
                       res.registry_generation == 24u &&
                       res.snapshot_generation == 24u,
                   "err=%s detail=%s matched=%u app=%u new=%u unch=%u gen=%llu",
                   lvmps_err_name(err),
                   e2.diag.detail ? e2.diag.detail : "", res.matched_types,
                   res.appended_types, res.new_current_types,
                   res.unchanged_current_types,
                   (unsigned long long)res.registry_generation);
        if (err != LV_OK) {
            return m1ty_finish(&tc, "m2_type_snapshot_test");
        }
        /* Field-for-field binding restored. */
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = e2.ts->get_type(e2.ts->ctx, SNAP_TYPE_ID, 1u, &rec, &e2.diag);
        m1ty_check(&tc, "imported_record_matches_source",
                   err == LV_OK && rec_eq(&rec, &v1_rec), "err=%s",
                   lvmps_err_name(err));
        memset(&root, 0, sizeof(root));
        root.struct_size = (uint32_t)sizeof(root);
        err = e2.ts->resolve_root(e2.ts->ctx, SNAP_TYPE_ID, 1u, &root, &e2.diag);
        m1ty_check(&tc, "imported_root_matches",
                   err == LV_OK && root.depth == 1u &&
                       root.root_type_id == LV_BASE_TYPE_MEMORY &&
                       strcmp(root.root_checker_id,
                              LVMPS_BASE_CHECKER_MEMORY_ID) == 0,
                   "err=%s depth=%u root=%llu", lvmps_err_name(err), root.depth,
                   (unsigned long long)root.root_type_id);
        /* Re-export reproduces identical canonical bytes (same binding).
         * Churn fresh heap blocks first: stale pointers into freed import
         * scratch storage must not be observable through get_type/export. */
        m2ty_churn(64, 8192u);
        {
            uint8_t *b2 = NULL;
            size_t b2len = 0u;
            err = m2ty_export(&e2, &b2, &b2len, NULL);
            m1ty_check(&tc, "import_reexport_identical",
                       err == LV_OK && b2len == snap1_len &&
                           memcmp(b2, snap1, snap1_len) == 0,
                       "err=%s len=%zu want=%zu", lvmps_err_name(err), b2len,
                       snap1_len);
            free(b2);
        }
        /* Idempotent re-import. */
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        err = m2ty_import(&e2, snap1, snap1_len, 0u, &res);
        m1ty_check(&tc, "reimport_idempotent",
                   err == LV_OK && res.appended_types == 0u &&
                       res.matched_types == 12u &&
                       res.new_current_types == 0u &&
                       res.unchanged_current_types == 12u &&
                       res.registry_generation == 24u,
                   "err=%s app=%u matched=%u gen=%llu", lvmps_err_name(err),
                   res.appended_types, res.matched_types,
                   (unsigned long long)res.registry_generation);
        /* Gate check against the recovered binding works once. */
        memset(&task, 0, sizeof(task));
        err = m1ty_make_task(&e2, 64u, 4u, 1u, &task);
        ok = err == LV_OK;
        if (ok) {
            memset(&tobs, 0, sizeof(tobs));
            memset(&req, 0, sizeof(req));
            memset(&rep, 0, sizeof(rep));
            err = m1ty_fill_request(&e2, &task, SNAP_TAG, &req);
            if (err == LV_OK) {
                err = lvmps_gate_invoke(e2.gate, &req, m1ty_target_count,
                                        &tobs, &rep, &e2.diag);
            }
            ok = err == LV_OK &&
                 rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
                 tobs.calls == 1 && tobs.effects == 1;
        }
        m1ty_check(&tc, "recovered_type_passes_gate", ok,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }

    /* ---------------- C. supersede v1 -> v2, views stay pinned ------------- */
    err = m2ty_add_versioned_pair(&e1, SNAP_TYPE_ID, SNAP_TAG, SNAP_TAG_NAME,
                                  2u, SNAP_CK_HASH_V2, NULL, model, mlen, mhash,
                                  m1ty_check_problem, NULL, &v2_rec);
    m1ty_check(&tc, "e1_register_v2", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_snapshot_test");
    }
    {
        lv_type_record cur;
        lv_type_record old;
        lv_type_pin pin;
        lv_type_root_info root;
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        err = e1.ts->get_current_type(e1.ts->ctx, SNAP_TYPE_ID, &cur, &e1.diag);
        m1ty_check(&tc, "current_is_v2",
                   err == LV_OK && cur.type_version == 2u &&
                       cur.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                   "err=%s ver=%llu status=%u", lvmps_err_name(err),
                   (unsigned long long)cur.type_version, cur.status);
        memset(&old, 0, sizeof(old));
        old.struct_size = (uint32_t)sizeof(old);
        err = e1.ts->get_type(e1.ts->ctx, SNAP_TYPE_ID, 1u, &old, &e1.diag);
        m1ty_check(&tc, "old_v1_superseded_immutable",
                   err == LV_OK &&
                       old.status == (uint32_t)LV_TYPE_STATUS_SUPERSEDED &&
                       rec_eq(&old, &v1_rec),
                   "err=%s status=%u", lvmps_err_name(err), old.status);
        /* TypePin: exact, never latest. */
        memset(&pin, 0, sizeof(pin));
        pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin.type_id = SNAP_TYPE_ID;
        pin.type_version = 1u;
        pin.content_hash = v1_rec.content_hash;
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        err = e1.ts->verify_type_pin(e1.ts->ctx, &pin, &cur, &e1.diag);
        m1ty_check(&tc, "pin_v1_verifies",
                   err == LV_OK && cur.type_version == 1u &&
                       cur.status == (uint32_t)LV_TYPE_STATUS_SUPERSEDED,
                   "err=%s", lvmps_err_name(err));
        pin.content_hash ^= 1u;
        err = e1.ts->verify_type_pin(e1.ts->ctx, &pin, &cur, &e1.diag);
        m1ty_check(&tc, "pin_wrong_hash_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e1.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e1.diag, LVMPS_DETAIL_PIN_MISMATCH),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e1.diag.detail ? e1.diag.detail : "");
        pin.content_hash = v1_rec.content_hash;
        pin.type_version = 99u;
        err = e1.ts->verify_type_pin(e1.ts->ctx, &pin, &cur, &e1.diag);
        m1ty_check(&tc, "pin_missing_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e1.diag.reason == LV_REASON_MISSING_COVERAGE &&
                       M2TY_DETAIL_IS(e1.diag, LVMPS_DETAIL_PIN_MISSING),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e1.diag.detail ? e1.diag.detail : "");
        /* v1 view stays VALID after v2 registration; old pin still checks. */
        {
            lv_check_view_info vi;
            lv_check_view_filter f;
            memset(&f, 0, sizeof(f));
            f.struct_size = (uint32_t)sizeof(f);
            f.type_id = SNAP_TYPE_ID;
            f.type_version = 1u;
            memset(&vi, 0, sizeof(vi));
            vi.struct_size = (uint32_t)sizeof(vi);
            err = e1.ts->get_check_view(e1.ts->ctx, &f, &vi, &e1.diag);
            m1ty_check(&tc, "old_view_still_valid_after_new_version",
                       err == LV_OK &&
                           vi.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                           vi.type_version == 1u &&
                           vi.cic_evidence_version ==
                               (uint32_t)LVMPS_CIC_EVIDENCE_VERSION,
                       "err=%s state=%u ev=%u", lvmps_err_name(err), vi.state,
                       vi.cic_evidence_version);
        }
        memset(&root, 0, sizeof(root));
        root.struct_size = (uint32_t)sizeof(root);
        err = e1.ts->resolve_root(e1.ts->ctx, SNAP_TYPE_ID, 1u, &root, &e1.diag);
        m1ty_check(&tc, "old_v1_root_ok", err == LV_OK && root.depth == 1u,
                   "err=%s", lvmps_err_name(err));
    }
    err = m2ty_export(&e1, &snap2, &snap2_len, &info);
    m1ty_check(&tc, "snap2_export",
               err == LV_OK && info.checker_count == 13u &&
                   info.type_count == 13u && info.current_type_count == 12u &&
                   info.generation == 26u,
               "err=%s chk=%u typ=%u cur=%u gen=%llu", lvmps_err_name(err),
               info.checker_count, info.type_count, info.current_type_count,
               (unsigned long long)info.generation);

    /* ---------------- D. import newer snapshot into e2 --------------------- */
    {
        lv_type_snapshot_import_result res;
        lv_type_record old;
        lv_type_record cur;
        /* Re-provide the v2 checker path (executable material) before the
         * snapshot that references it. */
        {
            lv_checker_record ck;
            err = reg_ck(&e2, 2u, SNAP_CK_HASH_V2, SNAP_TAG_NAME,
                         m1ty_check_legal, &ck);
            m1ty_check(&tc, "e2_reprovide_v2_checker", err == LV_OK,
                       "err=%s", lvmps_err_name(err));
        }
        /* VERIFY_ONLY first: planned counts, zero mutation. */
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        err = m2ty_import(&e2, snap2, snap2_len,
                          (uint32_t)LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY, &res);
        m1ty_check(&tc, "verify_only_plan",
                   err == LV_OK && res.appended_types == 1u &&
                       res.matched_types == 12u &&
                       res.status_updates == 1u &&
                       res.new_current_types == 1u &&
                       res.unchanged_current_types == 11u &&
                       res.registry_generation == 25u &&
                       res.snapshot_generation == 26u,
                   "err=%s app=%u matched=%u upd=%u new=%u gen=%llu", 
                   lvmps_err_name(err), res.appended_types, res.matched_types,
                   res.status_updates, res.new_current_types,
                   (unsigned long long)res.registry_generation);
        {
            lv_type_record still;
            memset(&still, 0, sizeof(still));
            still.struct_size = (uint32_t)sizeof(still);
            err = e2.ts->get_current_type(e2.ts->ctx, SNAP_TYPE_ID, &still,
                                          &e2.diag);
            m1ty_check(&tc, "verify_only_zero_mutation",
                       err == LV_OK && still.type_version == 1u,
                       "err=%s ver=%llu", lvmps_err_name(err),
                       (unsigned long long)still.type_version);
        }
        /* Actual newer merge: v2 appended current, v1 superseded. */
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        err = m2ty_import(&e2, snap2, snap2_len, 0u, &res);
        m1ty_check(&tc, "newer_merge_current_advances",
                   err == LV_OK && res.appended_types == 1u &&
                       res.matched_types == 12u &&
                       res.status_updates == 1u &&
                       res.new_current_types == 1u &&
                       res.unchanged_current_types == 11u &&
                       res.registry_generation == 27u,
                   "err=%s detail=%s app=%u matched=%u upd=%u new=%u gen=%llu",
                   lvmps_err_name(err),
                   e2.diag.detail ? e2.diag.detail : "", res.appended_types,
                   res.matched_types, res.status_updates,
                   res.new_current_types,
                   (unsigned long long)res.registry_generation);
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        err = e2.ts->get_current_type(e2.ts->ctx, SNAP_TYPE_ID, &cur, &e2.diag);
        m1ty_check(&tc, "newer_merge_current_is_v2",
                   err == LV_OK && cur.type_version == 2u &&
                       rec_eq(&cur, &v2_rec),
                   "err=%s ver=%llu", lvmps_err_name(err),
                   (unsigned long long)cur.type_version);
        memset(&old, 0, sizeof(old));
        old.struct_size = (uint32_t)sizeof(old);
        err = e2.ts->get_type(e2.ts->ctx, SNAP_TYPE_ID, 1u, &old, &e2.diag);
        m1ty_check(&tc, "newer_merge_v1_superseded",
                   err == LV_OK &&
                       old.status == (uint32_t)LV_TYPE_STATUS_SUPERSEDED &&
                       rec_eq(&old, &v1_rec),
                   "err=%s status=%u", lvmps_err_name(err), old.status);

        /* Old base-only snapshot cannot roll anything back. Churn heap first
         * and compare the re-exported bytes with a pre-merge export: the
         * existing user records must stay intact across the merge. */
        m2ty_churn(64, 8192u);
        {
            uint8_t *pre = NULL;
            size_t pre_len = 0u;
            uint8_t *post = NULL;
            size_t post_len = 0u;
            err = m2ty_export(&e2, &pre, &pre_len, NULL);
            memset(&res, 0, sizeof(res));
            res.struct_size = (uint32_t)sizeof(res);
            err = m2ty_import(&e2, base_snap, base_len, 0u, &res);
            m2ty_churn(64, 8192u);
            if (err == LV_OK) {
                err = m2ty_export(&e2, &post, &post_len, NULL);
            }
            m1ty_check(&tc, "merge_preserves_existing_records",
                       err == LV_OK && pre_len == post_len &&
                           memcmp(pre, post, pre_len) == 0,
                       "err=%s pre=%zu post=%zu", lvmps_err_name(err), pre_len,
                       post_len);
            free(pre);
            free(post);
        }
        memset(&res, 0, sizeof(res));
        res.struct_size = (uint32_t)sizeof(res);
        err = m2ty_import(&e2, base_snap, base_len, 0u, &res);
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        m1ty_check(&tc, "old_snapshot_no_rollback",
                   err == LV_OK && res.appended_types == 0u &&
                       res.status_updates == 0u && res.new_current_types == 0u &&
                       res.unchanged_current_types == 11u &&
                       res.registry_generation == 27u &&
                       e2.ts->get_current_type(e2.ts->ctx, SNAP_TYPE_ID, &cur,
                                               &e2.diag) == LV_OK &&
                       cur.type_version == 2u,
                   "err=%s detail=%s gen=%llu", lvmps_err_name(err),
                   e2.diag.detail ? e2.diag.detail : "",
                   (unsigned long long)res.registry_generation);

        /* e3: fresh base + checkers; restore latest snapshot byte-identical. */
        err = m1ty_env_start(&e3, 1, 1);
        if (err == LV_OK) {
            err = setup_checkers(&e3);
        }
        m1ty_check(&tc, "e3_fresh_start", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        if (err == LV_OK) {
            uint8_t *b3 = NULL;
            size_t b3len = 0u;
            memset(&res, 0, sizeof(res));
            res.struct_size = (uint32_t)sizeof(res);
            err = m2ty_import(&e3, snap2, snap2_len, 0u, &res);
            m1ty_check(&tc, "fresh_restore_snapshot",
                       err == LV_OK && res.appended_types == 2u &&
                           res.matched_types == 11u &&
                           res.new_current_types == 1u &&
                           res.unchanged_current_types == 11u &&
                           res.registry_generation == 26u &&
                           res.snapshot_generation == 26u,
                       "err=%s detail=%s app=%u matched=%u new=%u gen=%llu",
                       lvmps_err_name(err),
                       e3.diag.detail ? e3.diag.detail : "",
                       res.appended_types, res.matched_types,
                       res.new_current_types,
                       (unsigned long long)res.registry_generation);
            err = m2ty_export(&e3, &b3, &b3len, NULL);
            m1ty_check(&tc, "fresh_restore_reexport_identical",
                       err == LV_OK && b3len == snap2_len &&
                           memcmp(b3, snap2, snap2_len) == 0,
                       "err=%s len=%zu", lvmps_err_name(err), b3len);
            free(b3);
        }
        m1ty_env_stop(&e3);
    }

    /* ---------------- E. tamper tests against e4 (fresh, checkers) --------- */
    err = m1ty_env_start(&e4, 1, 1);
    if (err == LV_OK) {
        err = setup_checkers(&e4);
    }
    m1ty_check(&tc, "e4_tamper_env", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        lv_type_system_stats before;
        uint8_t *e4_before = NULL;
        size_t e4_before_len = 0u;
        uint8_t *mut = (uint8_t *)malloc(snap2_len + 8u);
        size_t name_off;
        size_t pat_off;
        uint8_t pat[24];

        memset(&before, 0, sizeof(before));
        before.struct_size = (uint32_t)sizeof(before);
        (void)e4.ts->stats(e4.ts->ctx, &before, &e4.diag);
        err = m2ty_export(&e4, &e4_before, &e4_before_len, NULL);
        m1ty_check(&tc, "e4_baseline_export", err == LV_OK, "err=%s",
                   lvmps_err_name(err));

        /* helper macro-like blocks: mutate a copy and import */
        /* 1) bad magic */
        memcpy(mut, snap2, snap2_len);
        mut[0] = 'X';
        err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
        m1ty_check(&tc, "tamper_magic",
                   err == LV_E_TYPE_MISMATCH &&
                       e4.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e4.diag, LVMPS_DETAIL_SNAPSHOT_MAGIC),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e4.diag.detail ? e4.diag.detail : "");
        /* 2) bad format (version checked before hash) */
        memcpy(mut, snap2, snap2_len);
        m2ty_put_u32le(mut + 8, 2u);
        err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
        m1ty_check(&tc, "tamper_version",
                   err == LV_E_TYPE_MISMATCH &&
                       e4.diag.reason == LV_REASON_VERSION_MISMATCH &&
                       M2TY_DETAIL_IS(e4.diag, LVMPS_DETAIL_SNAPSHOT_VERSION),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e4.diag.detail ? e4.diag.detail : "");
        /* 3) bad payload hash (flip last byte) */
        memcpy(mut, snap2, snap2_len);
        mut[snap2_len - 1u] ^= 0x01u;
        err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
        m1ty_check(&tc, "tamper_hash",
                   err == LV_E_TYPE_MISMATCH &&
                       e4.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e4.diag, LVMPS_DETAIL_SNAPSHOT_HASH),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e4.diag.detail ? e4.diag.detail : "");
        /* 4) truncated / trailing */
        memcpy(mut, snap2, snap2_len);
        err = m2ty_import(&e4, mut, snap2_len - 1u, 0u, NULL);
        m1ty_check(&tc, "tamper_truncated",
                   err == LV_E_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e4.diag,
                                      LVMPS_DETAIL_SNAPSHOT_MALFORMED),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e4.diag.detail ? e4.diag.detail : "");
        memcpy(mut, snap2, snap2_len);
        mut[snap2_len] = 0u;
        err = m2ty_import(&e4, mut, snap2_len + 1u, 0u, NULL);
        m1ty_check(&tc, "tamper_trailing",
                   err == LV_E_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e4.diag,
                                      LVMPS_DETAIL_SNAPSHOT_MALFORMED),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e4.diag.detail ? e4.diag.detail : "");

        /* 5) record tamper: rename the user type, recompute container hashes
         *    -> type content_hash mismatch (snapshot.record). */
        memcpy(mut, snap2, snap2_len);
        name_off = m2ty_find(mut, snap2_len, "user.m2ty.type.snap", 19u, 64u);
        ok = name_off != (size_t)-1;
        if (ok) {
            mut[name_off + 18u] = 'x';
            m2ty_fix_snapshot_hashes(mut, snap2_len);
            err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
            m1ty_check(&tc, "tamper_record_hash",
                       err == LV_E_TYPE_MISMATCH &&
                           e4.diag.reason == LV_REASON_TYPE_MISMATCH &&
                           M2TY_DETAIL_IS(e4.diag,
                                          LVMPS_DETAIL_SNAPSHOT_RECORD),
                       "err=%s detail=%s", lvmps_err_name(err),
                       e4.diag.detail ? e4.diag.detail : "");
        } else {
            m1ty_check(&tc, "tamper_record_hash", 0, "type name not found");
        }

        /* 6) base root tamper: change base.memory content_hash and fix hashes
         *    -> snapshot.base E_OUT_OF_SCOPE. */
        memcpy(mut, snap2, snap2_len);
        name_off = m2ty_find(mut, snap2_len, "base.memory", 11u, 64u);
        ok = name_off >= 64u + 12u;
        if (ok) {
            mut[name_off - 12u] ^= 0x01u;
            m2ty_fix_snapshot_hashes(mut, snap2_len);
            err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
            m1ty_check(&tc, "tamper_base_root",
                       err == LV_E_OUT_OF_SCOPE &&
                           e4.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                           M2TY_DETAIL_IS(e4.diag,
                                          LVMPS_DETAIL_SNAPSHOT_BASE),
                       "err=%s detail=%s", lvmps_err_name(err),
                       e4.diag.detail ? e4.diag.detail : "");
        } else {
            m1ty_check(&tc, "tamper_base_root", 0, "base.memory not found");
        }

        /* 7) missing member: overwrite the first member ref's version with 99
         *    -> snapshot.closure. */
        m2ty_put_u64le(pat, (uint64_t)LV_BASE_TYPE_MEMORY);
        m2ty_put_u64le(pat + 8, 1u);
        m2ty_put_u32le(pat + 16, (uint32_t)LV_TYPE_MEMBER_COMPONENT);
        m2ty_put_u32le(pat + 20, 0u);
        memcpy(mut, snap2, snap2_len);
        pat_off = m2ty_find(mut, snap2_len, pat, 24u, 64u);
        ok = pat_off != (size_t)-1;
        if (ok) {
            m2ty_put_u64le(mut + pat_off + 8u, 99u);
            m2ty_fix_snapshot_hashes(mut, snap2_len);
            err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
            m1ty_check(&tc, "tamper_missing_member_closure",
                       err == LV_E_TYPE_MISMATCH &&
                           e4.diag.reason == LV_REASON_MISSING_COVERAGE &&
                           M2TY_DETAIL_IS(e4.diag,
                                          LVMPS_DETAIL_SNAPSHOT_CLOSURE),
                       "err=%s detail=%s", lvmps_err_name(err),
                       e4.diag.detail ? e4.diag.detail : "");
        } else {
            m1ty_check(&tc, "tamper_missing_member_closure", 0,
                       "member pattern not found");
        }

        /* 8) self member: overwrite member id with the user type id -> root. */
        memcpy(mut, snap2, snap2_len);
        pat_off = m2ty_find(mut, snap2_len, pat, 24u, 64u);
        ok = pat_off != (size_t)-1;
        if (ok) {
            m2ty_put_u64le(mut + pat_off, SNAP_TYPE_ID);
            m2ty_fix_snapshot_hashes(mut, snap2_len);
            err = m2ty_import(&e4, mut, snap2_len, 0u, NULL);
            m1ty_check(&tc, "tamper_self_member_root",
                       err == LV_E_OUT_OF_SCOPE &&
                           e4.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                           M2TY_DETAIL_IS(e4.diag,
                                          LVMPS_DETAIL_SNAPSHOT_ROOT),
                       "err=%s detail=%s", lvmps_err_name(err),
                       e4.diag.detail ? e4.diag.detail : "");
        } else {
            m1ty_check(&tc, "tamper_self_member_root", 0,
                       "member pattern not found");
        }

        /* All tamper failures left e4 unchanged: counts, generation, bytes. */
        {
            lv_type_system_stats after;
            uint8_t *e4_after = NULL;
            size_t e4_after_len = 0u;
            memset(&after, 0, sizeof(after));
            after.struct_size = (uint32_t)sizeof(after);
            (void)e4.ts->stats(e4.ts->ctx, &after, &e4.diag);
            err = m2ty_export(&e4, &e4_after, &e4_after_len, NULL);
            m1ty_check(&tc, "tamper_attempts_zero_side_effect",
                       err == LV_OK && after.type_count == before.type_count &&
                           after.checker_count == before.checker_count &&
                           e4_after_len == e4_before_len &&
                           memcmp(e4_after, e4_before, e4_before_len) == 0,
                       "err=%s types=%u/%u", lvmps_err_name(err),
                       after.type_count, before.type_count);
            free(e4_after);
        }
        free(e4_before);
        free(mut);
    }
    m1ty_env_stop(&e4);

    /* ---------------- F. missing/mismatched checker, CIC re-judge --------- */
    err = m1ty_env_start(&e5, 1, 1);
    m1ty_check(&tc, "e5_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        err = m2ty_import(&e5, snap2, snap2_len, 0u, NULL);
        m1ty_check(&tc, "missing_checker_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e5.diag.reason == LV_REASON_MISSING_COVERAGE &&
                       M2TY_DETAIL_IS(e5.diag, LVMPS_DETAIL_SNAPSHOT_CHECKER),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e5.diag.detail ? e5.diag.detail : "");
        m1ty_env_stop(&e5);
    }

    err = m1ty_env_start(&e6, 1, 1);
    if (err == LV_OK) {
        lv_checker_record ck;
        err = reg_ck(&e6, 1u, UINT64_C(0xDEADBEEF), SNAP_TAG_NAME,
                     m1ty_check_legal, &ck);
    }
    m1ty_check(&tc, "e6_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        err = m2ty_import(&e6, snap2, snap2_len, 0u, NULL);
        m1ty_check(&tc, "checker_metadata_mismatch_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e6.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       M2TY_DETAIL_IS(e6.diag, LVMPS_DETAIL_SNAPSHOT_CHECKER),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e6.diag.detail ? e6.diag.detail : "");
        m1ty_env_stop(&e6);
    }

    /* CIC re-judge: PROBLEM -> snapshot.cic; missing decider -> preserved. */
    err = m1ty_env_start(&e10, 1, 1);
    if (err == LV_OK) {
        err = setup_checkers(&e10);
    }
    m1ty_check(&tc, "e10_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        lv_decider bad;
        lv_diag jd;
        memset(&bad, 0, sizeof(bad));
        memset(&jd, 0, sizeof(jd));
        bad.api_version = LVMPS_DECIDER_API_VERSION;
        bad.judge_kind = (uint32_t)LV_JUDGE_TYPE;
        bad.version = 1u;
        bad.id = "test.m2ty.bad-decider";
        bad.id_hash = lvmps_fnv1a64(bad.id, strlen(bad.id));
        bad.decide = bad_decide;
        (void)lvmps_judge_unbind(e10.judge, (uint32_t)LV_JUDGE_TYPE, &jd);
        err = lvmps_judge_bind(e10.judge, &bad, &jd);
        m1ty_check(&tc, "e10_bind_bad_decider", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        if (err == LV_OK) {
            lv_type_system_stats before;
            lv_type_system_stats after;
            int cic_ok;
            memset(&before, 0, sizeof(before));
            before.struct_size = (uint32_t)sizeof(before);
            (void)e10.ts->stats(e10.ts->ctx, &before, &e10.diag);
            err = m2ty_import(&e10, snap2, snap2_len, 0u, NULL);
            cic_ok = err == LV_E_TYPE_MISMATCH &&
                     e10.diag.reason == LV_REASON_TYPE_MISMATCH &&
                     M2TY_DETAIL_IS(e10.diag, LVMPS_DETAIL_SNAPSHOT_CIC);
            memset(&after, 0, sizeof(after));
            after.struct_size = (uint32_t)sizeof(after);
            (void)e10.ts->stats(e10.ts->ctx, &after, &e10.diag);
            m1ty_check(&tc, "import_cic_problem_rejected",
                       cic_ok && after.type_count == before.type_count,
                       "err=%s types=%u/%u", lvmps_err_name(err),
                       after.type_count, before.type_count);
        }
        m1ty_env_stop(&e10);
    }

    err = m1ty_env_start(&e11, 1, 1);
    if (err == LV_OK) {
        err = setup_checkers(&e11);
    }
    m1ty_check(&tc, "e11_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        lv_diag jd;
        memset(&jd, 0, sizeof(jd));
        (void)lvmps_judge_unbind(e11.judge, (uint32_t)LV_JUDGE_TYPE, &jd);
        err = m2ty_import(&e11, snap2, snap2_len, 0u, NULL);
        m1ty_check(&tc, "import_missing_decider_unjudged",
                   err == LV_E_UNJUDGED &&
                       e11.diag.reason == LV_REASON_CHECKER_UNAVAILABLE &&
                       M2TY_DETAIL_IS(e11.diag,
                                      LVMPS_DETAIL_SNAPSHOT_CIC),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(e11.diag.reason),
                   e11.diag.detail ? e11.diag.detail : "");
        m1ty_env_stop(&e11);
    }

    /* ---------------- G. conflict: reactivation / fork --------------------- */
    err = m1ty_env_start(&e8, 1, 1);
    if (err == LV_OK) {
        err = setup_checkers(&e8);
    }
    if (err == LV_OK) {
        lv_type_record r;
        err = m2ty_add_versioned_pair(&e8, SNAP_TYPE_ID, SNAP_TAG,
                                      SNAP_TAG_NAME, 1u, SNAP_CK_HASH_V1, NULL,
                                      model, mlen, mhash, m1ty_check_legal, NULL,
                                      &r);
        if (err == LV_OK) {
            err = m2ty_add_versioned_pair(&e8, SNAP_TYPE_ID, SNAP_TAG,
                                          SNAP_TAG_NAME, 2u, SNAP_CK_HASH_V2,
                                          NULL, model, mlen, mhash,
                                          m1ty_check_legal, NULL, &r);
        }
    }
    m1ty_check(&tc, "e8_current_v2", err == LV_OK, "err=%s",
               lvmps_err_name(err));

    err = m1ty_env_start(&e9, 1, 1);
    if (err == LV_OK) {
        err = setup_checkers(&e9);
    }
    if (err == LV_OK) {
        lv_type_record r;
        /* Register v2 first, then v1: current becomes v1 and v2 is in the
         * snapshot marked SUPERSEDED. Importing that into e8 (v1 exists
         * non-current, current is v2) is a fork/reactivation attempt. */
        err = m2ty_add_versioned_pair(&e9, SNAP_TYPE_ID, SNAP_TAG,
                                      SNAP_TAG_NAME, 2u, SNAP_CK_HASH_V2, NULL,
                                      model, mlen, mhash, m1ty_check_legal, NULL,
                                      &r);
        if (err == LV_OK) {
            err = m2ty_add_versioned_pair(&e9, SNAP_TYPE_ID, SNAP_TAG,
                                          SNAP_TAG_NAME, 1u, SNAP_CK_HASH_V1,
                                          NULL, model, mlen, mhash,
                                          m1ty_check_legal, NULL, &r);
        }
    }
    m1ty_check(&tc, "e9_current_v1", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        lv_type_record cur;
        err = m2ty_export(&e9, &snap9, &snap9_len, NULL);
        m1ty_check(&tc, "snap9_export", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        (void)e8.ts->get_current_type(e8.ts->ctx, SNAP_TYPE_ID, &cur, &e8.diag);
        ok = cur.type_version == 2u;
        err = m2ty_import(&e8, snap9, snap9_len, 0u, NULL);
        m1ty_check(&tc, "fork_reactivation_conflict",
                   ok && err == LV_E_TYPE_MISMATCH &&
                       e8.diag.reason == LV_REASON_VERSION_MISMATCH &&
                       M2TY_DETAIL_IS(e8.diag,
                                      LVMPS_DETAIL_SNAPSHOT_CONFLICT),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(e8.diag.reason),
                   e8.diag.detail ? e8.diag.detail : "");
        memset(&cur, 0, sizeof(cur));
        cur.struct_size = (uint32_t)sizeof(cur);
        ok = e8.ts->get_current_type(e8.ts->ctx, SNAP_TYPE_ID, &cur,
                                     &e8.diag) == LV_OK &&
             cur.type_version == 2u;
        m1ty_check(&tc, "fork_conflict_no_state_change", ok,
                   "current version changed after rejected import");
        m1ty_env_stop(&e9);
    }
    m1ty_env_stop(&e8);

    m1ty_env_stop(&e2);
    m1ty_env_stop(&e1);
    free(base_snap);
    free(snap1);
    free(snap2);
    free(snap9);
    return m1ty_finish(&tc, "m2_type_snapshot_test");
}

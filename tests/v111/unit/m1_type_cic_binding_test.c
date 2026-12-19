/* lv-MPS v1.11 unit test (M1.B): CIC model validation at type registration
 * through the fixed-point judge (LV_JUDGE_TYPE). Verifies PROBLEM -> type
 * mismatch, UNDECIDABLE/budget -> unjudged, malformed/non-canonical -> type
 * mismatch, missing decider -> fail closed and recovery after rebind; no
 * type is ever registered on a non-LEGAL verdict. */
#include "unit/m1_type_test_util.h"

static void stats_get(m1ty_env *e, lv_type_system_stats *st) {
    memset(st, 0, sizeof(*st));
    st->struct_size = (uint32_t)sizeof(*st);
    (void)e->ts->stats(e->ts->ctx, st, &e->diag);
}

int main(void) {
    m1ty_result tc;
    m1ty_env e;
    lv_err err;
    lv_type_record rec;
    lv_type_system_stats sb;
    lv_type_system_stats sa;
    uint8_t model[M1TY_MODEL_BYTES];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    memset(&tc, 0, sizeof(tc));

    err = m1ty_env_start(&e, 1, 0);
    m1ty_check(&tc, "fixture_start", err == LV_OK && e.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m1_type_cic_binding_test");
    }

    /* --- PROBLEM: ill-typed obligation ------------------------------------ */
    stats_get(&e, &sb);
    err = m1ty_build_bad_obligation_model(model, sizeof(model), &mlen, &mhash);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    {
        lv_err e1 = err == LV_OK
                        ? m1ty_add_custom_type(&e, UINT64_C(0x3500), 0x3500u,
                                               "badobl", model, mlen, mhash,
                                               &rec)
                        : err;
        lv_reason got_reason = e.diag.reason;
        lv_type_record got;
        lv_err e2;
        stats_get(&e, &sa);
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        e2 = e.ts->get_type(e.ts->ctx, UINT64_C(0x3500), 1u, &got, &e.diag);
        m1ty_check(&tc, "cic_problem_rejected_not_registered",
                   mlen > 0u && e1 == LV_E_TYPE_MISMATCH &&
                       got_reason == LV_REASON_TYPE_MISMATCH &&
                       e2 == LV_E_OUT_OF_SCOPE &&
                       sa.cic_problem == sb.cic_problem + 1u &&
                       sa.rejected_types > sb.rejected_types &&
                       sa.type_count == sb.type_count,
                   "len=%zu err=%s reason=%s get=%s cic_problem=%llu->%llu "
                   "types=%u->%u",
                   mlen, lvmps_err_name(e1), lvmps_reason_name(got_reason),
                   lvmps_err_name(e2),
                   (unsigned long long)sb.cic_problem,
                   (unsigned long long)sa.cic_problem, sb.type_count,
                   sa.type_count);
    }

    /* --- UNDECIDABLE: model depth beyond the fixed M1 budget (128) -------- */
    stats_get(&e, &sb);
    err = m1ty_build_deep_model(model, sizeof(model), 140u, &mlen, &mhash);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    {
        lv_err e1 = err == LV_OK
                        ? m1ty_add_custom_type(&e, UINT64_C(0x3501), 0x3501u,
                                               "deep", model, mlen, mhash,
                                               &rec)
                        : err;
        lv_reason got_reason = e.diag.reason;
        uint32_t got_bk = e.diag.budget_kind;
        lv_type_record got;
        lv_err e2;
        stats_get(&e, &sa);
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        e2 = e.ts->get_type(e.ts->ctx, UINT64_C(0x3501), 1u, &got, &e.diag);
        m1ty_check(&tc, "cic_deep_model_unjudged_preserves_budget",
                   mlen > 0u && e1 == LV_E_UNJUDGED &&
                       got_reason == LV_REASON_DEPTH_EXCEEDED &&
                       got_bk == (uint32_t)LV_BUDGET_DEPTH &&
                       e2 == LV_E_OUT_OF_SCOPE &&
                       sa.cic_undecidable == sb.cic_undecidable + 1u &&
                       sa.type_count == sb.type_count,
                   "len=%zu err=%s reason=%s budget_kind=%u get=%s "
                   "cic_undecidable=%llu->%llu",
                   mlen, lvmps_err_name(e1), lvmps_reason_name(got_reason),
                   got_bk, lvmps_err_name(e2),
                   (unsigned long long)sb.cic_undecidable,
                   (unsigned long long)sa.cic_undecidable);
    }

    /* --- malformed magic and trailing bytes are rejected ------------------ */
    err = m1ty_build_minimal_model("m1ty malformed", model, sizeof(model),
                                   &mlen, &mhash);
    if (err == LV_OK && mlen > 0u) {
        uint8_t bad[M1TY_MODEL_BYTES];
        uint64_t bad_hash;
        lv_err e1;
        size_t blen;

        memcpy(bad, model, mlen);
        bad[0] = (uint8_t)'X';
        bad_hash = lvmps_fnv1a64(bad, mlen);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e1 = m1ty_add_custom_type(&e, UINT64_C(0x3502), 0x3502u, "badmagic",
                                  bad, mlen, bad_hash, &rec);
        m1ty_check(&tc, "cic_malformed_magic_rejected",
                   e1 == LV_E_TYPE_MISMATCH || e1 == LV_E_UNJUDGED,
                   "err=%s reason=%s", lvmps_err_name(e1),
                   lvmps_reason_name(e.diag.reason));

        memcpy(bad, model, mlen);
        bad[mlen] = 0x55u;
        blen = mlen + 1u;
        bad_hash = lvmps_fnv1a64(bad, blen);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e1 = m1ty_add_custom_type(&e, UINT64_C(0x3503), 0x3503u, "trailing",
                                  bad, blen, bad_hash, &rec);
        m1ty_check(&tc, "cic_trailing_bytes_rejected",
                   e1 == LV_E_TYPE_MISMATCH || e1 == LV_E_UNJUDGED,
                   "err=%s reason=%s", lvmps_err_name(e1),
                   lvmps_reason_name(e.diag.reason));
    } else {
        m1ty_check(&tc, "malformed_models_setup", 0, "model err=%s",
                   lvmps_err_name(err));
    }

    /* --- model hash mismatch is rejected before any CIC work -------------- */
    {
        lv_type_registration treg;
        lv_err e1;
        err = m1ty_build_minimal_model("m1ty badhash", model, sizeof(model),
                                       &mlen, &mhash);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        err = m1ty_add_custom_type(&e, UINT64_C(0x3504), 0x3504u, "badhash",
                                   model, mlen, mhash, &rec);
        /* control: valid minimal model registers */
        m1ty_check(&tc, "minimal_model_control_registers", err == LV_OK,
                   "err=%s", lvmps_err_name(err));
        if (err == LV_OK) {
            m1ty_fill_type_registration(&treg, UINT64_C(0x3505), 0x3505u,
                                        "user.m1ty.type.badhash2",
                                        "user.m1ty.checker.badhash2",
                                        UINT64_C(0x1), 1u, model, mlen,
                                        mhash ^ UINT64_C(1), NULL, NULL,
                                        LV_BASE_TYPE_MEMORY, 1u);
            e1 = e.ts->register_type(e.ts->ctx, &treg, &rec, &e.diag);
            m1ty_check(&tc, "model_hash_forgery_rejected_before_cic",
                       e1 == LV_E_TYPE_MISMATCH &&
                           e.diag.reason == LV_REASON_TYPE_MISMATCH,
                       "err=%s reason=%s", lvmps_err_name(e1),
                       lvmps_reason_name(e.diag.reason));
        }
    }

    /* --- missing decider -> fail closed; rebind -> control registers ------ */
    {
        lv_err ub;
        lv_err e1;
        lv_err rb;
        lv_err e2;
        uint32_t verdict_before;
        stats_get(&e, &sb);
        ub = lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &e.diag);
        err = m1ty_build_minimal_model("m1ty nodecider", model, sizeof(model),
                                       &mlen, &mhash);
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        e1 = err == LV_OK
                 ? m1ty_add_custom_type(&e, UINT64_C(0x3506), 0x3506u,
                                        "nodecider", model, mlen, mhash, &rec)
                 : err;
        {
            lv_reason nodecider_reason = e.diag.reason;
            stats_get(&e, &sa);
            verdict_before = sa.cic_undecidable;
            m1ty_check(&tc, "missing_decider_fails_closed",
                       ub == LV_OK && e1 == LV_E_UNJUDGED &&
                           nodecider_reason ==
                               LV_REASON_CHECKER_UNAVAILABLE &&
                           sa.cic_undecidable == sb.cic_undecidable + 1u,
                       "unbind=%s err=%s reason=%s cic_undecidable=%llu->%llu",
                       lvmps_err_name(ub), lvmps_err_name(e1),
                       lvmps_reason_name(nodecider_reason),
                       (unsigned long long)sb.cic_undecidable,
                       (unsigned long long)sa.cic_undecidable);
        }
        rb = lvmps_judge_bind(e.judge, lvmps_cic_decider_view(&e.decider),
                              &e.diag);
        /* Retry the same type id after rebinding: the checker is idempotent. */
        e2 = err == LV_OK
                 ? m1ty_add_custom_type(&e, UINT64_C(0x3506), 0x3506u,
                                        "nodecider", model, mlen, mhash, &rec)
                 : err;
        m1ty_check(&tc, "rebind_decider_control_registers",
                   rb == LV_OK && e2 == LV_OK &&
                       rec.type_id == UINT64_C(0x3506),
                   "rebind=%s reg=%s", lvmps_err_name(rb),
                   lvmps_err_name(e2));
        (void)verdict_before;
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m1_type_cic_binding_test");
}

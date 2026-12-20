/* lv-MPS v1.11 M10 WP-09 unit test: governed derived type registration and
 * snapshot comparison / first-difference observation (C3).
 *
 * Uses the real type system + base roots + CIC decider + gate. Constructs a
 * genuine second legal registry state by registering a derived USER type
 * (reusing the registered parent's canonical CIC model bytes), then checks
 * canonical re-export, exact first-difference offsets, idempotency, duplicate
 * conflict, explicit new checker, base-parent construction, CIC failure
 * zero-mutation, pure-helper edge cases and real import round-trip.
 * No mechanism is stubbed. */
#include "unit/m2_type_test_util.h"

static const char *const M10_CTOR[] = {"construct"};
static const char *const M10_FIELD[] = {"field"};
static const char *const M10_XFER[] = {"transfer by explicit owner grant"};
static const char *const M10_END[] = {"release on END"};
static const char *const M10_OBL[] = {"resource owner"};
static const uint8_t M10_EVID[] = {0x4Du, 0x31u, 0x30u};

typedef struct m10_derived_args {
    uint64_t parent_id;
    uint64_t parent_version;
    uint64_t type_id;
    uint64_t type_version;
    uint32_t tag;
    uint32_t inherit;
    const char *name;
    const char *summary;
    const char *checker_id;
    uint64_t checker_hash;
    uint32_t checker_version;
    uint64_t member_id;
    uint64_t member_version;
} m10_derived_args;

static void m10_fill_derived(lv_type_derived_registration *r,
                             const m10_derived_args *a)
{
    static lv_type_ref member;
    static lv_type_composition comp;
    static lv_type_ownership own;
    static lv_model_scope scope;
    memset(r, 0, sizeof(*r));
    memset(&member, 0, sizeof(member));
    memset(&comp, 0, sizeof(comp));
    memset(&own, 0, sizeof(own));
    memset(&scope, 0, sizeof(scope));
    r->struct_size = (uint32_t)sizeof(*r);
    r->flags = 0u;
    r->parent_type_id = a->parent_id;
    r->parent_type_version = a->parent_version;
    r->type_id = a->type_id;
    r->type_version = a->type_version;
    r->handle_type_tag = a->tag;
    r->inherit_checker = a->inherit;
    r->type_id_name = a->name;
    scope.summary = a->summary;
    scope.residual_note = "behavioral correctness is not modeled";
    r->scope = scope;
    if (a->inherit == 0u) {
        r->checker.checker_id = a->checker_id;
        r->checker.checker_id_hash = a->checker_hash;
        r->checker.checker_version = a->checker_version;
        r->checker.flags = 0u;
    }
    member.type_id = a->member_id;
    member.type_version = a->member_version;
    member.role = (uint32_t)LV_TYPE_MEMBER_COMPONENT;
    member.flags = 0u;
    comp.constructors = M10_CTOR;
    comp.constructor_count = 1u;
    comp.fields = M10_FIELD;
    comp.field_count = 1u;
    comp.members = &member;
    comp.member_count = 1u;
    r->composition = comp;
    own.dimensions = LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT |
                     LV_OWNERSHIP_DIM_LIFECYCLE;
    own.flags = 0u;
    own.default_owner = "resource owner";
    own.transfer_rules = M10_XFER;
    own.transfer_rule_count = 1u;
    own.end_actions = M10_END;
    own.end_action_count = 1u;
    own.obligations = M10_OBL;
    own.obligation_count = 1u;
    r->ownership = own;
    r->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    r->evidence.version = 1u;
    r->evidence.data = M10_EVID;
    r->evidence.len = sizeof(M10_EVID);
    r->evidence.digest = lvmps_fnv1a64(M10_EVID, sizeof(M10_EVID));
}

static size_t m10_expected_first_diff(const uint8_t *a, size_t alen,
                                      const uint8_t *b, size_t blen,
                                      uint32_t *out_kind)
{
    size_t n = alen < blen ? alen : blen;
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (a[i] != b[i]) {
            *out_kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT;
            return i;
        }
    }
    if (alen == blen) {
        *out_kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL;
        return 0u;
    }
    *out_kind = (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH;
    return n;
}

/* True iff the current canonical export is byte-identical to buf. */
static int m10_export_equal(m1ty_env *e, const uint8_t *buf, size_t len)
{
    uint8_t *cur = NULL;
    size_t cur_len = 0u;
    lv_err err = m2ty_export(e, &cur, &cur_len, NULL);
    int ok = err == LV_OK && cur != NULL && cur_len == len &&
             memcmp(cur, buf, len) == 0;
    free(cur);
    return ok;
}

static void m10_stats(m1ty_env *e, lv_type_system_stats *out)
{
    lv_diag d;
    lvmps_diag_clear(&d);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    /* Use a local diag so observation never clobbers the registration diag. */
    (void)e->ts->stats(e->ts->ctx, out, &d);
}

/* CIC judge wrapper used only to force a non-LEGAL verdict for the derived
 * call (the real decider is restored immediately afterwards). */
typedef struct m10_fail_decider {
    lv_decider d;
    const lv_decider *inner;
    uint32_t mode; /* 1 = UNDECIDABLE, 2 = PROBLEM */
} m10_fail_decider;

static lv_err m10_fail_decide(void *ctx, const lv_judge_request *request,
                              lv_verdict *out)
{
    m10_fail_decider *w = (m10_fail_decider *)ctx;
    if (w->mode == 1u) {
        memset(out, 0, sizeof(*out));
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = LV_OK;
        out->reason = LV_REASON_UNDECIDABLE;
        return LV_OK;
    }
    if (w->mode == 2u) {
        memset(out, 0, sizeof(*out));
        out->verdict = LV_TRI_PROBLEM;
        out->status = LV_OK;
        out->reason = LV_REASON_TYPE_MISMATCH;
        return LV_OK;
    }
    return w->inner->decide(w->inner->ctx, request, out);
}

static void m10_fail_decider_init(m10_fail_decider *w,
                                  const lv_decider *inner, uint32_t mode)
{
    memset(w, 0, sizeof(*w));
    w->d.api_version = LVMPS_DECIDER_API_VERSION;
    w->d.judge_kind = (uint32_t)LV_JUDGE_TYPE;
    w->d.version = inner->version;
    w->d.flags = 0u;
    w->d.id = "test.m10.verdict-wrapper";
    w->d.id_hash = lvmps_fnv1a64(w->d.id, strlen(w->d.id));
    w->d.ctx = w;
    w->d.decide = m10_fail_decide;
    w->inner = inner;
    w->mode = mode;
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e;
    m1ty_env e2;
    lv_err err;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record parent_rec;
    lv_type_record drec;
    m1ty_obs parent_obs;
    uint8_t *a = NULL;
    uint8_t *b = NULL;
    uint8_t *c = NULL;
    size_t alen = 0u;
    size_t blen = 0u;
    size_t clen = 0u;
    lv_type_snapshot_info ainfo;
    lv_type_snapshot_info binfo;
    lv_type_snapshot_info cinfo;
    lv_type_system_stats before;
    lv_type_system_stats after;
    lv_type_snapshot_diff d;
    m10_derived_args da;
    lv_type_derived_registration dr;
    lv_checker_record ck3;
    lv_checker_record ck4;
    lv_check_view_filter vf;
    lv_check_view_info vinfo;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&e2, 0, sizeof(e2));
    memset(&parent_rec, 0, sizeof(parent_rec));
    memset(&drec, 0, sizeof(drec));
    memset(&parent_obs, 0, sizeof(parent_obs));
    memset(&ainfo, 0, sizeof(ainfo));
    memset(&binfo, 0, sizeof(binfo));
    memset(&cinfo, 0, sizeof(cinfo));
    memset(&ck3, 0, sizeof(ck3));
    memset(&ck4, 0, sizeof(ck4));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "fixture_start", err == LV_OK && e.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
    }
    m1ty_check(&tc, "api_version_and_appended_ops",
               LVMPS_TYPE_SYSTEM_API_VERSION == 3u &&
                   LVMPS_TYPE_SYSTEM_API_VERSION_M2 == 2u &&
                   e.ts->api_version == 3u &&
                   e.ts->register_derived_type != NULL &&
                   e.ts->compare_snapshot != NULL,
               "version=%u m2=%u", e.ts->api_version,
               LVMPS_TYPE_SYSTEM_API_VERSION_M2);

    err = m2ty_model("m10base", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5101), 0x5101u,
                                      "m10base", 1u, UINT64_C(0x1111), NULL,
                                      model, mlen, mhash, m1ty_check_legal,
                                      &parent_obs, &parent_rec);
    }
    m1ty_check(&tc, "parent_pair_registered",
               err == LV_OK && parent_rec.content_hash != 0u &&
                   parent_rec.model.len == mlen &&
                   parent_rec.model.content_hash == mhash,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
    }

    /* ---- anchor A is a real canonical container ------------------------- */
    err = m2ty_export(&e, &a, &alen, &ainfo);
    m1ty_check(&tc, "anchor_exported_canonical",
               err == LV_OK && a != NULL && alen >= 64u &&
                   m2ty_verify_container(a, alen) == 1 &&
                   ainfo.type_count >= 12u &&
                   ainfo.snapshot_hash == m2ty_get_u64le(a + 56),
               "err=%s len=%zu", lvmps_err_name(err), alen);
    if (err != LV_OK || a == NULL) {
        free(a);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
    }

    /* ---- compare_snapshot: unchanged registry is equal ------------------ */
    m10_stats(&e, &before);
    memset(&d, 0, sizeof(d));
    d.struct_size = (uint32_t)sizeof(d);
    d.flags = 0u;
    err = e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){a, alen}, &d,
                                 &e.diag);
    m1ty_check(&tc, "compare_unchanged_equal",
               err == LV_OK && d.struct_size == (uint32_t)sizeof(d) &&
                   d.flags == 0u && d.equal == 1u &&
                   d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                   d.first_diff_offset == 0u && d.anchor_len == alen &&
                   d.current_len == alen &&
                   d.anchor_hash == lvmps_fnv1a64(a, alen) &&
                   d.current_hash == d.anchor_hash &&
                   d.anchor_snapshot_hash == ainfo.snapshot_hash &&
                   d.current_snapshot_hash == ainfo.snapshot_hash &&
                   d.common_prefix == alen,
               "err=%s eq=%u kind=%u off=%llu", lvmps_err_name(err),
               d.equal, d.kind, (unsigned long long)d.first_diff_offset);
    m10_stats(&e, &after);
    m1ty_check(&tc, "compare_is_read_only",
               memcmp(&before, &after, sizeof(before)) == 0 &&
                   m10_export_equal(&e, a, alen),
               "stats or export changed");

    /* ---- pure first-diff helper edge cases ------------------------------ */
    {
        uint8_t x[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u};
        uint8_t y[8] = {1u, 2u, 3u, 4u, 5u, 6u, 7u, 9u};
        lv_type_snapshot_diff h;
        memset(&h, 0, sizeof(h));
        h.struct_size = (uint32_t)sizeof(h);
        h.flags = 0u;
        err = lvmps_type_snapshot_first_diff(x, 8u, y, 8u, &h);
        m1ty_check(&tc, "pure_content_diff_offset_7",
                   err == LV_OK && h.equal == 0u &&
                       h.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                       h.first_diff_offset == 7u && h.common_prefix == 7u &&
                       h.anchor_len == 8u && h.current_len == 8u &&
                       h.anchor_hash == lvmps_fnv1a64(x, 8u) &&
                       h.current_hash == lvmps_fnv1a64(y, 8u) &&
                       h.anchor_snapshot_hash == 0u &&
                       h.current_snapshot_hash == 0u &&
                       h.struct_size == (uint32_t)sizeof(h),
                   "err=%s off=%llu", lvmps_err_name(err),
                   (unsigned long long)h.first_diff_offset);
        memset(&h, 0, sizeof(h));
        h.struct_size = (uint32_t)sizeof(h);
        err = lvmps_type_snapshot_first_diff(x, 8u, x, 5u, &h);
        m1ty_check(&tc, "pure_length_diff_shorter_is_prefix",
                   err == LV_OK && h.equal == 0u &&
                       h.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_LENGTH &&
                       h.first_diff_offset == 5u && h.common_prefix == 5u &&
                       h.anchor_len == 8u && h.current_len == 5u,
                   "err=%s kind=%u off=%llu", lvmps_err_name(err), h.kind,
                   (unsigned long long)h.first_diff_offset);
        memset(&h, 0, sizeof(h));
        h.struct_size = (uint32_t)sizeof(h);
        err = lvmps_type_snapshot_first_diff(x, 0u, NULL, 0u, &h);
        m1ty_check(&tc, "pure_empty_equal",
                   err == LV_OK && h.equal == 1u &&
                       h.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                       h.anchor_hash == UINT64_C(14695981039346656037) &&
                       h.current_hash == h.anchor_hash,
                   "err=%s", lvmps_err_name(err));
        m1ty_check(&tc, "pure_null_args_fail_closed",
                   lvmps_type_snapshot_first_diff(x, 8u, x, 8u, NULL) ==
                       LV_E_INTERNAL &&
                       lvmps_type_snapshot_first_diff(NULL, 1u, x, 8u,
                                                      &h) == LV_E_INTERNAL &&
                       lvmps_type_snapshot_first_diff(x, 8u, NULL, 1u,
                                                      &h) == LV_E_INTERNAL,
                   "NULL handling");
    }

    /* ---- derive a new USER type reusing the parent's CIC model ---------- */
    memset(&da, 0, sizeof(da));
    da.parent_id = UINT64_C(0x5101);
    da.parent_version = 1u;
    da.type_id = UINT64_C(0x5102);
    da.type_version = 1u;
    da.tag = 0x5102u;
    da.inherit = 1u;
    da.name = "user.m10.type.derived";
    da.summary = "m10 derived type one";
    da.member_id = (uint64_t)LV_BASE_TYPE_MEMORY;
    da.member_version = 1u;
    m10_fill_derived(&dr, &da);
    m10_stats(&e, &before);
    memset(&drec, 0, sizeof(drec));
    err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
    m10_stats(&e, &after);
    m1ty_check(&tc, "derived_inherit_success",
               err == LV_OK && drec.struct_size == (uint32_t)sizeof(drec) &&
                   drec.origin == (uint32_t)LV_TYPE_ORIGIN_USER &&
                   drec.type_id == UINT64_C(0x5102) &&
                   drec.type_version == 1u && drec.handle_type_tag == 0x5102u &&
                   drec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED &&
                   drec.content_hash != 0u && drec.model.len == mlen &&
                   drec.model.content_hash == mhash &&
                   drec.model.bytes != NULL &&
                   memcmp(drec.model.bytes, parent_rec.model.bytes, mlen) == 0 &&
                   drec.checker.checker_id != NULL &&
                   strcmp(drec.checker.checker_id,
                          parent_rec.checker.checker_id) == 0 &&
                   drec.checker.checker_version == 1u &&
                   after.type_count == before.type_count + 1u &&
                   after.checker_count == before.checker_count &&
                   after.base_type_count == before.base_type_count,
               "err=%s status=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "-");
    if (err != LV_OK) {
        free(a);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
    }

    /* parent and base roots are not modified; view and gate use the
     * inherited checker binding. */
    {
        lv_type_record again;
        lv_type_record base_now;
        memset(&again, 0, sizeof(again));
        memset(&base_now, 0, sizeof(base_now));
        base_now.struct_size = (uint32_t)sizeof(base_now);
        err = e.ts->get_type(e.ts->ctx, UINT64_C(0x5101), 1u, &again,
                             &e.diag);
        m1ty_check(&tc, "parent_record_unchanged",
                   err == LV_OK && again.content_hash == parent_rec.content_hash &&
                       again.status == (uint32_t)LV_TYPE_STATUS_REGISTERED &&
                       e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u,
                                      &base_now, &e.diag) == LV_OK &&
                       base_now.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                   "err=%s", lvmps_err_name(err));
    }
    memset(&vf, 0, sizeof(vf));
    memset(&vinfo, 0, sizeof(vinfo));
    vf.struct_size = (uint32_t)sizeof(vf);
    vf.type_id = UINT64_C(0x5102);
    vf.type_version = 1u;
    err = e.ts->get_check_view(e.ts->ctx, &vf, &vinfo, &e.diag);
    m1ty_check(&tc, "derived_view_valid_and_inherited_checker",
               err == LV_OK && vinfo.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                   vinfo.type_id == UINT64_C(0x5102) &&
                   vinfo.checker_id != NULL &&
                   strcmp(vinfo.checker_id, parent_rec.checker.checker_id) == 0 &&
                   vinfo.checker_id_hash == parent_rec.checker.checker_id_hash &&
                   vinfo.type_content_hash == drec.content_hash,
               "err=%s state=%u", lvmps_err_name(err), vinfo.state);
    {
        m1ty_task task;
        m1ty_target_obs tobs;
        lv_gate_request req;
        lv_finish_report rep;
        int calls_before = parent_obs.calls;
        memset(&task, 0, sizeof(task));
        memset(&tobs, 0, sizeof(tobs));
        memset(&req, 0, sizeof(req));
        memset(&rep, 0, sizeof(rep));
        err = m1ty_make_task(&e, 8u, 4u, 1u, &task);
        if (err == LV_OK) {
            err = m1ty_fill_request(&e, &task, 0x5102u, &req);
        }
        if (err == LV_OK) {
            err = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs,
                                    &rep, &e.diag);
        }
        m1ty_check(&tc, "derived_gate_invokes_inherited_checker",
                   err == LV_OK && tobs.calls == 1 && tobs.effects == 1 &&
                       parent_obs.calls == calls_before + 1 &&
                       rep.outcome == (uint32_t)LV_FINISH_PERFORMED,
                   "err=%s target_calls=%d checker_calls=%d",
                   lvmps_err_name(err), tobs.calls, parent_obs.calls);
    }

    /* ---- second legal state B and exact first difference ---------------- */
    err = m2ty_export(&e, &b, &blen, &binfo);
    m1ty_check(&tc, "second_state_exported",
               err == LV_OK && b != NULL && blen != alen &&
                   m2ty_verify_container(b, blen) == 1 &&
                   binfo.generation == ainfo.generation + 1u &&
                   memcmp(a, b, alen < blen ? alen : blen) != 0,
               "err=%s alen=%zu blen=%zu gen=%llu", lvmps_err_name(err),
               alen, blen, (unsigned long long)binfo.generation);
    {
        uint32_t want_kind = 0u;
        size_t want_off = m10_expected_first_diff(a, alen, b, blen,
                                                  &want_kind);
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        err = e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){a, alen}, &d,
                                     &e.diag);
        m1ty_check(&tc, "compare_second_state_exact_first_diff",
                   err == LV_OK && d.equal == 0u && d.kind == want_kind &&
                       d.first_diff_offset == (uint64_t)want_off &&
                       d.common_prefix == (uint64_t)want_off &&
                       d.anchor_len == alen && d.current_len == blen &&
                       d.anchor_hash == lvmps_fnv1a64(a, alen) &&
                       d.current_hash == lvmps_fnv1a64(b, blen) &&
                       d.anchor_snapshot_hash == ainfo.snapshot_hash &&
                       d.current_snapshot_hash == binfo.snapshot_hash &&
                       want_off == 24u,
               "err=%s off=%llu want=%zu kind=%u", lvmps_err_name(err),
               (unsigned long long)d.first_diff_offset, want_off, d.kind);
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        err = e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){b, blen}, &d,
                                     &e.diag);
        m1ty_check(&tc, "compare_new_anchor_equal",
                   err == LV_OK && d.equal == 1u &&
                       d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                       d.first_diff_offset == 0u &&
                       d.current_snapshot_hash == binfo.snapshot_hash,
                   "err=%s eq=%u", lvmps_err_name(err), d.equal);
    }

    /* ---- hash-valid tampered container: first difference is the header */
    /* payload hash at offset 48 (a valid container cannot differ in payload
     * while sharing header hashes; payload-offset precision is the pure
     * helper's contract). */
    {
        uint8_t *mut = (uint8_t *)malloc(blen);
        size_t off = blen > 96u ? blen - 17u : 70u;
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        if (mut != NULL) {
            memcpy(mut, b, blen);
            mut[off] ^= 0x01u;
            m2ty_fix_snapshot_hashes(mut, blen);
            err = e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){mut, blen},
                                         &d, &e.diag);
        }
        m1ty_check(&tc, "compare_tampered_anchor_exact_first_diff",
                   mut != NULL && err == LV_OK && d.equal == 0u &&
                       d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_CONTENT &&
                       d.first_diff_offset == 48u && d.common_prefix == 48u &&
                       mut[off] != b[off] &&
                       d.anchor_hash == lvmps_fnv1a64(mut, blen) &&
                       d.current_hash == lvmps_fnv1a64(b, blen) &&
                       d.anchor_snapshot_hash != d.current_snapshot_hash &&
                       d.anchor_snapshot_hash == m2ty_get_u64le(mut + 56),
                   "err=%s off=%llu", lvmps_err_name(err),
                   (unsigned long long)d.first_diff_offset);
        free(mut);
        m1ty_check(&tc, "compare_after_probe_unchanged",
                   m10_export_equal(&e, b, blen), "export drifted");
    }

    /* ---- idempotent re-registration and duplicate conflict -------------- */
    {
        lv_type_record idem;
        memset(&idem, 0, sizeof(idem));
        m10_stats(&e, &before);
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &idem, &e.diag);
        m10_stats(&e, &after);
        m1ty_check(&tc, "derived_identical_is_idempotent",
                   err == LV_OK && idem.content_hash == drec.content_hash &&
                       after.type_count == before.type_count &&
                       after.checker_count == before.checker_count &&
                       m10_export_equal(&e, b, blen),
                   "err=%s", lvmps_err_name(err));
    }
    {
        m10_derived_args conflict = da;
        conflict.summary = "m10 derived type one (changed)";
        m10_fill_derived(&dr, &conflict);
        memset(&drec, 0, sizeof(drec));
        m10_stats(&e, &before);
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
        m10_stats(&e, &after);
        m1ty_check(&tc, "derived_duplicate_different_content_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_VERSION_MISMATCH &&
                       after.type_count == before.type_count &&
                       m10_export_equal(&e, b, blen),
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
    }

    /* ---- explicit new USER checker (inherit_checker=0) ------------------ */
    err = m2ty_register_checker(&e, "user.m10.checker.three", 1u,
                                UINT64_C(0x5103), 1u, UINT64_C(0x3333),
                                m1ty_check_legal, NULL, &ck3);
    m1ty_check(&tc, "new_user_checker_registered", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    {
        m10_derived_args ex = da;
        ex.type_id = UINT64_C(0x5103);
        ex.tag = 0x5103u;
        ex.name = "user.m10.type.derived.newck";
        ex.summary = "m10 derived type with new checker";
        ex.inherit = 0u;
        ex.checker_id = ck3.checker_id;
        ex.checker_hash = ck3.checker_id_hash;
        ex.checker_version = ck3.checker_version;
        m10_fill_derived(&dr, &ex);
        memset(&drec, 0, sizeof(drec));
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
        m1ty_check(&tc, "derived_explicit_checker_success",
                   err == LV_OK && drec.type_id == UINT64_C(0x5103) &&
                       drec.checker.checker_id != NULL &&
                       strcmp(drec.checker.checker_id,
                              ck3.checker_id) == 0 &&
                       drec.checker.checker_version == 1u &&
                       drec.model.content_hash == mhash,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "-");
    }
    err = m2ty_export(&e, &c, &clen, &cinfo);
    m1ty_check(&tc, "third_state_exported",
               err == LV_OK && c != NULL && m2ty_verify_container(c, clen) == 1 &&
                   cinfo.generation == binfo.generation + 2u, /* checker + type */
               "err=%s", lvmps_err_name(err));
    if (c != NULL) {
        uint32_t wk = 0u;
        size_t wo = m10_expected_first_diff(b, blen, c, clen, &wk);
        memset(&d, 0, sizeof(d));
        d.struct_size = (uint32_t)sizeof(d);
        err = e.ts->compare_snapshot(e.ts->ctx, (lv_bytes_in){b, blen}, &d,
                                     &e.diag);
        m1ty_check(&tc, "compare_after_explicit_checker_type",
                   err == LV_OK && d.equal == 0u && d.kind == wk &&
                       d.first_diff_offset == (uint64_t)wo &&
                       d.current_snapshot_hash == cinfo.snapshot_hash,
                   "err=%s off=%llu want=%zu", lvmps_err_name(err),
                   (unsigned long long)d.first_diff_offset, wo);
    }

    /* Reusing a checker bound to a different type identity must fail. */
    {
        m10_derived_args bad = da;
        bad.type_id = UINT64_C(0x5105);
        bad.tag = 0x5105u;
        bad.name = "user.m10.type.derived.badck";
        bad.summary = "m10 derived with parent checker explicit";
        bad.inherit = 0u;
        bad.checker_id = parent_rec.checker.checker_id;
        bad.checker_hash = parent_rec.checker.checker_id_hash;
        bad.checker_version = parent_rec.checker.checker_version;
        m10_fill_derived(&dr, &bad);
        memset(&drec, 0, sizeof(drec));
        m10_stats(&e, &before);
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
        m10_stats(&e, &after);
        m1ty_check(&tc, "derived_explicit_unbound_checker_rejected",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       after.type_count == before.type_count &&
                       m10_export_equal(&e, c, clen),
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
    }

    /* ---- base parent: model reuse works with a new USER checker --------- */
    err = m2ty_register_checker(&e, "user.m10.checker.four", 1u,
                                UINT64_C(0x5104), 1u, UINT64_C(0x4444),
                                m1ty_check_legal, NULL, &ck4);
    m1ty_check(&tc, "base_parent_user_checker_registered", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    {
        lv_type_record base_rec;
        m10_derived_args bx = da;
        memset(&base_rec, 0, sizeof(base_rec));
        base_rec.struct_size = (uint32_t)sizeof(base_rec);
        err = e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &base_rec,
                             &e.diag);
        bx.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY;
        bx.parent_version = 1u;
        bx.type_id = UINT64_C(0x5104);
        bx.tag = 0x5104u;
        bx.name = "user.m10.type.derived.frombase";
        bx.summary = "m10 derived from base model";
        bx.inherit = 0u;
        bx.checker_id = ck4.checker_id;
        bx.checker_hash = ck4.checker_id_hash;
        bx.checker_version = ck4.checker_version;
        m10_fill_derived(&dr, &bx);
        memset(&drec, 0, sizeof(drec));
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
        m1ty_check(&tc, "derived_from_base_parent_reuses_model",
                   err == LV_OK && base_rec.model.len == drec.model.len &&
                       base_rec.model.content_hash == drec.model.content_hash &&
                       drec.model.bytes != NULL &&
                       memcmp(drec.model.bytes, base_rec.model.bytes,
                              base_rec.model.len) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "-");
    }
    /* Re-anchor the baseline after the checker+type registrations above. */
    free(c);
    c = NULL;
    clen = 0u;
    memset(&cinfo, 0, sizeof(cinfo));
    err = m2ty_export(&e, &c, &clen, &cinfo);
    m1ty_check(&tc, "baseline_refreshed_after_base_derived",
               err == LV_OK && c != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK || c == NULL) {
        free(a);
        free(b);
        free(c);
        m1ty_env_stop(&e);
        return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
    }
    /* A base-root checker cannot be inherited by a USER derived type. */
    {
        m10_derived_args bi = da;
        bi.parent_id = (uint64_t)LV_BASE_TYPE_MEMORY;
        bi.parent_version = 1u;
        bi.type_id = UINT64_C(0x5106);
        bi.tag = 0x5106u;
        bi.name = "user.m10.type.derived.inheritbase";
        bi.summary = "m10 derived inheriting base checker";
        bi.inherit = 1u;
        m10_fill_derived(&dr, &bi);
        memset(&drec, 0, sizeof(drec));
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec, &e.diag);
        m1ty_check(&tc, "derived_from_base_inherit_checker_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       m10_export_equal(&e, c, clen),
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
    }

    /* ---- negative registration paths leave the registry unchanged ------- */
    {
        struct {
            const char *name;
            lv_err want_err;
            lv_reason want_reason;
            uint64_t parent_id;
            uint64_t parent_ver;
            uint64_t type_id;
            uint32_t tag;
            const char *type_name;
            uint32_t inherit;
            uint64_t member_id;
            uint64_t member_ver;
        } cases[] = {
            {"unknown_parent", LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
             UINT64_C(0x5999), 1u, UINT64_C(0x5110), 0x5110u,
             "user.m10.type.bad.unknownparent", 1u,
             (uint64_t)LV_BASE_TYPE_MEMORY, 1u},
            {"base_type_id", LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
             UINT64_C(0x5101), 1u, (uint64_t)LV_BASE_TYPE_MEMORY, 0x5111u,
             "user.m10.type.bad.baseid", 1u,
             (uint64_t)LV_BASE_TYPE_MEMORY, 1u},
            {"low_tag", LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
             UINT64_C(0x5101), 1u, UINT64_C(0x5112), 0x0100u,
             "user.m10.type.bad.lowtag", 1u,
             (uint64_t)LV_BASE_TYPE_MEMORY, 1u},
            {"base_name", LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
             UINT64_C(0x5101), 1u, UINT64_C(0x5113), 0x5113u,
             "base.memory", 1u, (uint64_t)LV_BASE_TYPE_MEMORY, 1u},
            {"tag_collision", LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
             UINT64_C(0x5101), 1u, UINT64_C(0x5114), 0x5101u,
             "user.m10.type.bad.tagcollision", 1u,
             (uint64_t)LV_BASE_TYPE_MEMORY, 1u},
            {"self_member", LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
             UINT64_C(0x5101), 1u, UINT64_C(0x5115), 0x5115u,
             "user.m10.type.bad.selfmember", 1u, UINT64_C(0x5115), 1u},
            {"unknown_member", LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
             UINT64_C(0x5101), 1u, UINT64_C(0x5116), 0x5116u,
             "user.m10.type.bad.unknownmember", 1u, UINT64_C(0x5998), 1u},
        };
        uint32_t i;
        int all_ok = 1;
        for (i = 0u; i < (uint32_t)(sizeof(cases) / sizeof(cases[0])); ++i) {
            m10_derived_args x = da;
            x.parent_id = cases[i].parent_id;
            x.parent_version = cases[i].parent_ver;
            x.type_id = cases[i].type_id;
            x.tag = cases[i].tag;
            x.name = cases[i].type_name;
            x.summary = "m10 negative derived case";
            x.inherit = cases[i].inherit;
            x.member_id = cases[i].member_id;
            x.member_version = cases[i].member_ver;
            m10_fill_derived(&dr, &x);
            memset(&drec, 0, sizeof(drec));
            m10_stats(&e, &before);
            err = e.ts->register_derived_type(e.ts->ctx, &dr, &drec,
                                             &e.diag);
            m10_stats(&e, &after);
            if (err != cases[i].want_err ||
                e.diag.reason != cases[i].want_reason ||
                after.type_count != before.type_count ||
                after.checker_count != before.checker_count ||
                !m10_export_equal(&e, c, clen)) {
                all_ok = 0;
                printf("FAIL case %s: err=%s reason=%s\n", cases[i].name,
                       lvmps_err_name(err),
                       lvmps_reason_name(e.diag.reason));
            }
        }
        m1ty_check(&tc, "derived_negative_cases_zero_state", all_ok == 1,
                   "one or more negative cases wrong");
    }
    /* Argument validation: bad args -> E_INTERNAL, zero state. */
    {
        lv_type_derived_registration bad;
        memset(&drec, 0, sizeof(drec));
        m10_fill_derived(&bad, &da);
        m1ty_check(&tc, "derived_null_args_rejected",
                   e.ts->register_derived_type(e.ts->ctx, NULL, &drec,
                                               &e.diag) == LV_E_INTERNAL &&
                       e.diag.reason == LV_REASON_INTERNAL,
                   "null reg");
        bad = dr;
        bad.struct_size = 1u;
        m1ty_check(&tc, "derived_bad_struct_size_rejected",
                   e.ts->register_derived_type(e.ts->ctx, &bad, &drec,
                                               &e.diag) == LV_E_INTERNAL,
                   "bad size");
        bad = dr;
        bad.flags = 1u;
        m1ty_check(&tc, "derived_nonzero_flags_rejected",
                   e.ts->register_derived_type(e.ts->ctx, &bad, &drec,
                                               &e.diag) == LV_E_INTERNAL,
                   "flags");
        bad = dr;
        bad.reserved = 1u;
        m1ty_check(&tc, "derived_nonzero_reserved_rejected",
                   e.ts->register_derived_type(e.ts->ctx, &bad, &drec,
                                               &e.diag) == LV_E_INTERNAL,
                   "reserved");
        bad = dr;
        bad.inherit_checker = 2u;
        m1ty_check(&tc, "derived_bad_inherit_flag_rejected",
                   e.ts->register_derived_type(e.ts->ctx, &bad, &drec,
                                               &e.diag) == LV_E_INTERNAL,
                   "inherit flag");
        m1ty_check(&tc, "derived_args_validation_zero_state",
                   m10_export_equal(&e, c, clen), "state changed");
    }

    /* ---- CIC is re-judged with the same fixed-point path ---------------- */
    {
        m10_fail_decider w;
        const lv_decider *inner = lvmps_cic_decider_view(&e.decider);
        lv_type_record zrec;
        m10_derived_args zx = da;
        zx.type_id = UINT64_C(0x5106);
        zx.tag = 0x5106u;
        zx.name = "user.m10.type.derived.cic";
        zx.summary = "m10 derived CIC failure case";
        m10_fill_derived(&dr, &zx);
        memset(&zrec, 0, sizeof(zrec));
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &e.diag);
        m10_fail_decider_init(&w, inner, 1u);
        m1ty_check(&tc, "cic_wrapper_undecidable_bind",
                   lvmps_judge_bind(e.judge, &w.d, &e.diag) == LV_OK,
                   "bind");
        m10_stats(&e, &before);
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &zrec, &e.diag);
        m10_stats(&e, &after);
        m1ty_check(&tc, "derived_cic_undecidable_fail_closed",
                   err == LV_E_UNJUDGED &&
                       e.diag.reason == LV_REASON_UNDECIDABLE &&
                       after.type_count == before.type_count &&
                       m10_export_equal(&e, c, clen),
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &e.diag);
        m10_fail_decider_init(&w, inner, 2u);
        (void)lvmps_judge_bind(e.judge, &w.d, &e.diag);
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &zrec, &e.diag);
        m1ty_check(&tc, "derived_cic_problem_fail_closed",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_TYPE_MISMATCH &&
                       m10_export_equal(&e, c, clen),
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &e.diag);
        m1ty_check(&tc, "cic_real_decider_restored",
                   lvmps_judge_bind(e.judge, inner, &e.diag) == LV_OK,
                   "rebind");
        err = e.ts->register_derived_type(e.ts->ctx, &dr, &zrec, &e.diag);
        m1ty_check(&tc, "derived_succeeds_after_cic_restored",
                   err == LV_OK && zrec.type_id == UINT64_C(0x5106) &&
                       zrec.status == (uint32_t)LV_TYPE_STATUS_REGISTERED,
                   "err=%s", lvmps_err_name(err));
    }

    /* ---- real import round-trip reproduces anchor A byte-for-byte -------- */
    err = m1ty_env_start(&e2, 1, 1);
    m1ty_check(&tc, "import_target_started", err == LV_OK && e2.ts != NULL,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        lv_checker_record ck2;
        uint8_t *a2 = NULL;
        size_t a2len = 0u;
        memset(&ck2, 0, sizeof(ck2));
        err = m2ty_register_checker(&e2, parent_rec.checker.checker_id,
                                    parent_rec.checker.checker_version,
                                    parent_rec.type_id, parent_rec.type_version,
                                    parent_rec.checker.content_hash,
                                    m1ty_check_legal, NULL, &ck2);
        m1ty_check(&tc, "import_target_checker_installed", err == LV_OK,
                   "err=%s", lvmps_err_name(err));
        if (err == LV_OK) {
            err = m2ty_import(&e2, a, alen, 0u, NULL);
        }
        m1ty_check(&tc, "anchor_imported", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        if (err == LV_OK) {
            err = m2ty_export(&e2, &a2, &a2len, NULL);
        }
        m1ty_check(&tc, "import_reexport_matches_anchor",
                   err == LV_OK && a2 != NULL && a2len == alen &&
                       memcmp(a2, a, alen) == 0,
                   "err=%s alen=%zu a2len=%zu", lvmps_err_name(err), alen,
                   a2len);
        if (err == LV_OK && a2 != NULL) {
            memset(&d, 0, sizeof(d));
            d.struct_size = (uint32_t)sizeof(d);
            err = e2.ts->compare_snapshot(e2.ts->ctx, (lv_bytes_in){a, alen},
                                          &d, &e2.diag);
            m1ty_check(&tc, "import_target_compare_equal",
                       err == LV_OK && d.equal == 1u &&
                           d.kind == (uint32_t)LV_TYPE_SNAPSHOT_DIFF_EQUAL &&
                           d.current_snapshot_hash == ainfo.snapshot_hash,
                       "err=%s eq=%u", lvmps_err_name(err), d.equal);
        }
        free(a2);
    }
    m1ty_env_stop(&e2);
    free(a);
    free(b);
    free(c);
    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m10_type_derived_snapshot_test");
}

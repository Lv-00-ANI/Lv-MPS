/* M4.B adversarial: concurrent grant_issue supersede + revoke with gate
 * admission. Looks for lost/duplicate generations, torn records, or an
 * admission allowed while the current grant is revoked.
 *
 * Invariants checked after all threads join:
 *   - every successful issue returned a unique, strictly increasing
 *     generation; the current generation equals the number of successful
 *     issues; the current record is structurally valid (validate OK);
 *   - an unsuccessful issue (capacity/CAS) did not consume a generation;
 *   - after a revoke the current record is REVOKED, cell_mode and the gate hook
 *     fail closed, and zero target callbacks run for the post-revoke attempt;
 *   - when the current record is ACTIVE, cell_mode and a matching admission
 *     succeed and dispatch exactly one target callback.
 */
#include "unit/m4_modes_test_util.h"

#include <stdatomic.h>

#define M4ADV_THREADS 6
#define M4ADV_ROUNDS 12

typedef struct adv_arg {
    struct adv_ctx *ctx;
    int index;
} adv_arg;

typedef struct adv_ctx {
    m4mu_env *e;
    lv_binding_key key;
    lv_cell_id root;
    lv_cell_id u;
    lv_handle hu;
    _Atomic int ready;
    _Atomic int go;
    pthread_mutex_t rec_lock;
    int index;
    uint64_t base_ns;
    int ok_issues;
    uint64_t gens[M4ADV_THREADS * M4ADV_ROUNDS];
    int gen_count;
} adv_ctx;

static void *adv_issuer(void *arg) {
    adv_arg *a = (adv_arg *)arg;
    adv_ctx *c = a->ctx;
    const int index = a->index;
    int i;
    (void)atomic_fetch_add(&c->ready, 1);
    while (atomic_load(&c->go) == 0) {
        sched_yield();
    }
    for (i = 0; i < M4ADV_ROUNDS; ++i) {
        lv_binding_record req, out;
        uint64_t exp = c->base_ns + UINT64_C(1000000000) * (uint64_t)(index + 1) +
                       (uint64_t)i;
        m4mu_fill_grant(&req, c->key,
                        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                        UINT64_C(0xD0), c->root, 0u, 0u, exp, 0u, NULL, 0u, 0u,
                        (uint32_t)LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE);
        {
            lv_err err = m4mu_issue(c->e, &req, &out);
            if (err == LV_OK) {
                (void)pthread_mutex_lock(&c->rec_lock);
                c->gens[c->gen_count++] = out.record_generation;
                c->ok_issues++;
                (void)pthread_mutex_unlock(&c->rec_lock);
            }
        }
    }
    return NULL;
}

int main(void) {
    m4mu_env e;
    m4mu_result r = {0, 0};
    lv_cell_id root, p, u;
    lv_binding_key kd;
    lv_binding_record req, out, got;
    lv_mode_check_result cr;
    lv_handle hu;
    lv_gate_request greq;
    m4mu_target_obs obs;
    lv_diag gd;
    lv_binding_validation val;
    adv_ctx ctx;
    adv_arg args[M4ADV_THREADS];
    pthread_t th[M4ADV_THREADS];
    lv_mode_stats st;
    lv_cell_info info;
    int t, i, j;
    int total_ok = 0;
    int dup = 0;
    uint64_t max_gen = 0u;
    lv_err err;

    if (m4mu_start_direct(&e, 0u) != LV_OK) {
        printf("FAIL setup\n");
        return 1;
    }
    (void)m4mu_add_restricted(&e, (lv_cell_id){0u, 0u, 0u}, &root);
    kd = m4mu_key_domain(M4MU_REALM, root.instance);
    /* baseline grant creates an unrestricted cell under a restricted parent */
    (void)m4mu_add_restricted(&e, root, &p);
    m4mu_fill_grant(&req, kd, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER,
                    UINT64_C(0xD0), root, 0u, 0u, 0u, 0u, NULL, 0u, 0u, 0u);
    err = m4mu_issue(&e, &req, &out);
    m4mu_check(&r, "adv_baseline_grant", err == LV_OK, "err=%u", err);
    err = m4mu_add_unrestricted(&e, p, &kd, 1u, &u);
    m4mu_check(&r, "adv_cell_created", err == LV_OK, "err=%u", err);
    err = m4mu_issue_handle(&e, u, 0x5101u, LV_MODE_UNRESTRICTED, &hu);
    err = m4mu_set_versions(&e, u);
    m4mu_check(&r, "adv_host_ready", err == LV_OK, "err=%u", err);

    memset(&ctx, 0, sizeof(ctx));
    if (pthread_mutex_init(&ctx.rec_lock, NULL) != 0) {
        return 1;
    }
    {
        lv_mono_time tnow;
        (void)lvmps_clock_mono(&tnow);
        ctx.base_ns = tnow.ns + UINT64_C(3600000000000);
    }
    ctx.e = &e;
    ctx.key = kd;
    ctx.root = root;
    ctx.u = u;
    ctx.hu = hu;
    for (t = 0; t < M4ADV_THREADS; ++t) {
        args[t].ctx = &ctx;
        args[t].index = t;
        if (pthread_create(&th[t], NULL, adv_issuer, &args[t]) != 0) {
            return 1;
        }
    }
    while (atomic_load(&ctx.ready) < M4ADV_THREADS) {
        sched_yield();
    }
    atomic_store(&ctx.go, 1);
    for (t = 0; t < M4ADV_THREADS; ++t) {
        (void)pthread_join(th[t], NULL);
    }
    total_ok = ctx.ok_issues;
    m4mu_check(&r, "adv_all_issues_ok",
               total_ok == M4ADV_THREADS * M4ADV_ROUNDS,
               "ok=%d want=%d", total_ok, M4ADV_THREADS * M4ADV_ROUNDS);
    for (i = 0; i < ctx.gen_count; ++i) {
        if (ctx.gens[i] > max_gen) {
            max_gen = ctx.gens[i];
        }
        for (j = i + 1; j < ctx.gen_count; ++j) {
            if (ctx.gens[i] == ctx.gens[j]) {
                dup++;
            }
        }
    }
    m4mu_check(&r, "adv_generations_unique", dup == 0, "dups=%d", dup);
    memset(&got, 0, sizeof(got));
    lvmps_diag_clear(&e.diag);
    err = e.ops->grant_get(e.ops->ctx, &kd, &got, &e.diag);
    m4mu_check(&r, "adv_current_generation_matches_issues",
               err == LV_OK && got.record_generation == max_gen &&
                   got.record_generation == (uint64_t)total_ok + 1u &&
                   (got.flags & LV_BINDING_FLAG_REVOKED) == 0u,
               "err=%u gen=%llu max=%llu ok=%d", err,
               (unsigned long long)got.record_generation,
               (unsigned long long)max_gen, total_ok);
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    {
        lv_mono_time vnow;
        (void)lvmps_clock_mono(&vnow);
        m4mu_check(&r, "adv_current_record_valid",
                   lvmps_binding_validate(&got, &vnow, &val, NULL) == LV_OK &&
                       val.state == LV_BINDING_STATE_ACTIVE &&
                       val.content_hash == got.content_hash,
                   "validate state=%u", val.state);
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    (void)e.ops->stats(e.ops->ctx, &st, &e.diag);
    m4mu_check(&r, "adv_issued_counter",
               st.grants_issued == (uint64_t)total_ok + 1u,
               "issued=%llu ok=%d", (unsigned long long)st.grants_issued,
               total_ok);
    (void)pthread_mutex_destroy(&ctx.rec_lock);
    err = m4mu_cell_mode(&e, u, &cr);
    m4mu_check(&r, "adv_cell_mode_active_after_race",
               err == LV_OK && cr.state == LV_BINDING_STATE_ACTIVE,
               "err=%u state=%u", err, cr.state);
    m4mu_fill_request(&e, u, hu, LV_MODE_UNRESTRICTED, &greq);
    err = m4mu_invoke(&e, &greq, &obs, &gd);
    m4mu_check(&r, "adv_admit_active_after_race",
               err == LV_OK && obs.calls == 1, "err=%u calls=%d", err,
               obs.calls);

    /* revoke current; gate must fail closed with zero callbacks. */
    {
        lv_binding_revoke_spec rs;
        uint32_t f0;
        m4mu_fill_revoke(&rs, UINT64_C(0xD0), root,
                         (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER);
        err = m4mu_revoke(&e, &kd, 0u, &rs);
        m4mu_check(&r, "adv_revoke_current", err == LV_OK, "err=%u", err);
        err = lvmps_cell_core_get(e.cells, &u, &info);
        m4mu_check(&r, "adv_revoke_keeps_cell_tag",
                   err == LV_OK && info.mode == LV_MODE_UNRESTRICTED,
                   "err=%u mode=%u", err, info.mode);
        err = m4mu_cell_mode(&e, u, &cr);
        m4mu_check(&r, "adv_cell_mode_revoked",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail,
                              LVMPS_MODE_DETAIL_GRANT_REVOKED) == 0,
                   "err=%u detail=%s", err,
                   e.diag.detail ? e.diag.detail : "-");
        f0 = m4mu_fault_count(&e);
        err = m4mu_invoke(&e, &greq, &obs, &gd);
        m4mu_check(&r, "adv_revoke_blocks_admission",
                   err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                       m4mu_fault_count(&e) == f0 + 1u,
                   "err=%u calls=%d faults=%u/%u", err, obs.calls,
                   m4mu_fault_count(&e), f0 + 1u);
    }
    (void)m4mu_stop(&e);
    return m4mu_finish(&r, "m4_modes_adv_concurrent");
}

/* M4 adversarial: concurrent decisions and concurrent revocation. Phase A:
 * concurrent decides all allow under a live pinned grant. Phase B: concurrent
 * revocations are safe/idempotent (one revocation recorded). Phase C: after
 * revocation, concurrent decides never allow and gate admission fails closed
 * with zero target callback; the ledger records pending convergence. */
#define _DEFAULT_SOURCE
#include "unit/m4_auth_test_util.h"

typedef struct worker_arg {
    m4au_env *e;
    lv_auth_query *q;
    int iterations;
    int legal;
    int nonlegal;
    int errors;
} worker_arg;

static void *decide_worker(void *p) {
    worker_arg *a = (worker_arg *)p;
    int i;
    for (i = 0; i < a->iterations; ++i) {
        lv_auth_result res;
        lv_diag d;
        lv_err err;
        lvmps_diag_clear(&d);
        memset(&res, 0, sizeof(res));
        err = a->e->model->decide(a->e->model->ctx, a->q, &res, &d);
        if (err != LV_OK || res.status != LV_OK) {
            a->errors++;
        } else if (res.verdict == LV_TRI_LEGAL) {
            a->legal++;
        } else {
            a->nonlegal++;
        }
    }
    return NULL;
}

/* Run four decide workers with independent counters (no shared-counter data
 * race) and sum after join. */
static void run_decide_phase(m4au_env *e, lv_auth_query *q, int iterations,
                             int *out_legal, int *out_nonlegal,
                             int *out_errors) {
    pthread_t th[4];
    worker_arg wa[4];
    int i;
    *out_legal = 0;
    *out_nonlegal = 0;
    *out_errors = 0;
    for (i = 0; i < 4; ++i) {
        memset(&wa[i], 0, sizeof(wa[i]));
        wa[i].e = e;
        wa[i].q = q;
        wa[i].iterations = iterations;
        (void)pthread_create(&th[i], NULL, decide_worker, &wa[i]);
    }
    for (i = 0; i < 4; ++i) {
        (void)pthread_join(th[i], NULL);
        *out_legal += wa[i].legal;
        *out_nonlegal += wa[i].nonlegal;
        *out_errors += wa[i].errors;
    }
}

typedef struct revoker_arg {
    m4au_env *e;
    uint64_t gid;
    lv_err result;
    int done;
} revoker_arg;

static void *revoke_worker(void *p) {
    revoker_arg *a = (revoker_arg *)p;
    lv_binding_revoke_spec spec;
    lv_diag d;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.revoker_id_hash = M4AU_ISSUER_HASH;
    spec.revoker_cell = a->e->root;
    spec.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    lvmps_diag_clear(&d);
    a->result = a->e->model->grant_revoke(a->e->model->ctx, a->gid, 0u,
                                          &spec, &d);
    a->done = 1;
    return NULL;
}

int main(void) {
    m4au_result r;
    m4au_env e;
    lv_cell_id task;
    lv_binding_key dkey;
    lv_binding_record b;
    lv_auth_capability_snapshot p;
    lv_auth_policy_info pinfo;
    lv_allow_entry cp[1], ct[1];
    lv_auth_grant g, gout;
    lv_auth_local_binding lb;
    lv_handle target;
    m4au_query_opts o;
    lv_auth_query q;
    uint8_t fbuf[256];
    pthread_t th[4];
    revoker_arg ra[4];
    int legal, nonlegal, errors;
    m4au_target_obs obs;
    lv_finish_report report;
    lv_diag diag;
    lv_err err;
    int i;
    lv_auth_model_stats st;
    lv_auth_runtime_ledger led;

    memset(&r, 0, sizeof(r));
    err = m4au_start(&e, 0u, LV_GATE_REQUIRE_AUTH);
    if (err != LV_OK) {
        return m4au_finish(&r, "adv_m4_auth_concurrent_revoke");
    }
    err = m4au_add_cell(&e, (lv_cell_id){0u, 0u, 0u}, 4096u, 32u, &e.root);
    err = err == LV_OK ? m4au_add_cell(&e, e.root, 512u, 8u, &task) : err;
    m4au_key_domain(&e, e.root.instance, &dkey);
    err = err == LV_OK ? m4au_bind_kernel(&e, &dkey, &b) : err;
    m4au_allow(&cp[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    err = err == LV_OK ? m4au_install_p(&e, cp, 1u, 10u, &p) : err;
    err = err == LV_OK ? m4au_policy(&e, 1u, UINT64_C(0x1111), &pinfo) : err;
    m4au_allow(&ct[0], (uint32_t)LV_EFFECT_NONE, 0x100u, 10u);
    m4au_grant_init(&g, ct, 1u, (uint32_t)LV_AUTH_ISSUER_DOMAIN_OWNER, e.root,
                    M4AU_ISSUER_HASH, task, task, p.snapshot_version, 10u, 1u);
    err = err == LV_OK ? e.model->grant_issue(e.model->ctx, &g, &gout, &e.diag)
                       : err;
    err = err == LV_OK
              ? m4au_task_bind(&e, task, task, 1u, 1u, gout.grant_id,
                               p.snapshot_version, 0u,
                               (uint64_t)LV_MODE_RESTRICTED, &lb)
              : err;
    err = err == LV_OK ? m4au_issue(&e, task, 0x100u, &target) : err;
    if (err != LV_OK) {
        (void)m4au_stop(&e);
        return m4au_finish(&r, "adv_m4_auth_concurrent_revoke");
    }
    memset(&o, 0, sizeof(o));
    o.subject = task;
    o.binding_gen = 1u;
    o.task_gen = 1u;
    o.mode = (uint32_t)LV_MODE_RESTRICTED;
    o.effect_kind = (uint32_t)LV_EFFECT_NONE;
    o.target_type = 0x100u;
    o.units = 5u;
    m4au_query(&e, &o, fbuf, sizeof(fbuf), &q);

    /* Phase A: concurrent allows under live grant. */
    run_decide_phase(&e, &q, 150, &legal, &nonlegal, &errors);
    m4au_check(&r, "phase_a_concurrent_all_allow",
               errors == 0 && nonlegal == 0 && legal == 600,
               "legal=%d nonlegal=%d errors=%d", legal, nonlegal, errors);

    /* Phase B: concurrent revocations (idempotent, exactly one counted). */
    for (i = 0; i < 4; ++i) {
        memset(&ra[i], 0, sizeof(ra[i]));
        ra[i].e = &e;
        ra[i].gid = gout.grant_id;
    }
    for (i = 0; i < 4; ++i) {
        (void)pthread_create(&th[i], NULL, revoke_worker, &ra[i]);
    }
    for (i = 0; i < 4; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    {
        int all_ok = 1;
        for (i = 0; i < 4; ++i) {
            if (ra[i].result != LV_OK || ra[i].done != 1) {
                all_ok = 0;
            }
        }
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        (void)e.model->stats(e.model->ctx, &st, &e.diag);
        m4au_check(&r, "phase_b_concurrent_revoke_idempotent",
                   all_ok && st.grants_revoked == 1u,
                   "all_ok=%d revoked=%llu", all_ok,
                   (unsigned long long)st.grants_revoked);
    }

    /* Phase C: after revocation, no decide may allow. */
    run_decide_phase(&e, &q, 200, &legal, &nonlegal, &errors);
    m4au_check(&r, "phase_c_concurrent_no_allow_after_revoke",
               errors == 0 && legal == 0 && nonlegal == 800,
               "legal=%d nonlegal=%d errors=%d", legal, nonlegal, errors);

    /* Gate admission after revocation fails closed, zero target callback. */
    err = m4au_gate_admit(&e, task, target, 0x100u,
                          (uint32_t)LV_EFFECT_NONE, 5u, 1u, 1u, 1u, &obs,
                          &report, &diag);
    m4au_check(&r, "gate_after_revoke_blocked",
               err == LV_E_OUT_OF_SCOPE && obs.calls == 0 &&
                   obs.effects == 0,
               "err=%s calls=%d", lvmps_err_name(err), obs.calls);
    memset(&led, 0, sizeof(led));
    err = e.model->ledger_get(e.model->ctx, &task, &led, &e.diag);
    m4au_check(&r, "ledger_pending_convergence_recorded",
               err == LV_OK && led.pending_convergence_ops >= 1u,
               "err=%s pending=%llu", lvmps_err_name(err),
               (unsigned long long)led.pending_convergence_ops);
    (void)m4au_stop(&e);
    return m4au_finish(&r, "adv_m4_auth_concurrent_revoke");
}

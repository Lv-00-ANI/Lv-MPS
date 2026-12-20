/* M10 WP-15 unit: U-UNKNOWN commit fault injection and dual-writer commit.
 * Injects post-commit durable-record failures through a wrapping real store
 * (the git commit already exists): commit must report COMMIT_UNKNOWN, never
 * success, candidate_rules_active=0; a later status query finalizes from git.
 * Two update handles committing the same candidate concurrently: exactly one
 * succeeds, the other fails named and never activates candidate rules. */
#include "unit/m10_a1_test_util.h"
#include <pthread.h>

#define CHECK(cond, msg) do { \
    if (!(cond)) { fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, (msg)); return 0; } \
} while (0)

typedef struct wrap_store {
    lv_store_ops ops;
    const lv_store_ops *orig;
    int armed;
    int did_fail;
    const char *prefix;
} wrap_store;

static wrap_store *g_wrap;

static lv_err wrap_publish(lv_store *store, const lv_store_object_spec *spec,
                           lv_store_write_result *out, lv_diag *diag)
{
    wrap_store *w = g_wrap;
    if (w != NULL && w->armed && !w->did_fail && spec != NULL &&
        spec->name != NULL && w->prefix != NULL &&
        strncmp(spec->name, w->prefix, strlen(w->prefix)) == 0) {
        w->did_fail = 1; w->armed = 0;
        if (out != NULL) { memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); }
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY;
            diag->detail = LVMPS_STORE_DETAIL_IO;
        }
        return LV_E_NOT_READY;
    }
    return w->orig->publish_object(store, spec, out, diag);
}

static void wrap_store_init(wrap_store *w, const lv_store_ops *orig)
{
    memset(w, 0, sizeof(*w));
    memcpy(&w->ops, orig, sizeof(*orig));
    w->ops.publish_object = wrap_publish;
    w->orig = orig;
    g_wrap = w;
}

/* Open a fresh env whose update service writes through the wrapping store. */
static int wrapped_ready(m10a1_env *e, const char *tag, wrap_store *w)
{
    if (!m10a1_env_init(e, tag)) return 0;
    if (!m10a1_prepare_artifacts(e, "loader_ok.so")) return 0;
    wrap_store_init(w, e->u.sops);
    e->u.sops = &w->ops;
    if (!m6cu_open_update(&e->u)) return 0;
    m10a1_fill_context(e);
    m10a1_make_candidate(e, 0u, "deploy-a1-unknown");
    if (!m10a1_stage_compat_a0(e)) return 0;
    { lv_diag d; if ((lv_err)m10a1_run_a1(e, 4096u, 65536u, 8u, &d) != LV_OK) return m6cu_fail("unknown A1", &d); }
    if (!m10a1_check_a2_a3(e)) return 0;
    return 1;
}

static int unknown_injection(const char *prefix)
{
    m10a1_env e; wrap_store w; lv_diag d; lv_err err; lv_update_attempt st;
    lv_update_generation gen; lv_git_oid oid;
    if (!wrapped_ready(&e, "a1unknown", &w)) return 0;
    m10a1_fill_commit_request(&e, 0u, 1u, M6CU_KERNEL_AUTH_REF);
    w.prefix = prefix; w.armed = 1; w.did_fail = 0;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->commit(e.u.upd, &e.cmr, &e.cmres, &d);
    if (w.did_fail != 1) {
        fprintf(stderr, "unknown_injection(%s): did_fail=%d err=%s detail=%s state=%u\n",
                prefix, w.did_fail, lvmps_err_name(err),
                d.detail != NULL ? d.detail : "(null)", e.cmres.state);
    }
    CHECK(w.did_fail == 1, "injected store failure was reached after git commit");
    CHECK(err == LV_E_NOT_READY && d.status == LV_E_NOT_READY &&
          d.reason == LV_REASON_UNKNOWN_OUTCOME && d.detail != NULL &&
          strcmp(d.detail, "update.commit_unknown") == 0, "commit reports update.commit_unknown");
    CHECK((e.cmres.flags & LV_UPDATE_COMMIT_FLAG_COMMIT_UNKNOWN) != 0u &&
          e.cmres.state == (uint32_t)LV_UPDATE_COMMITTING &&
          e.cmres.candidate_rules_active == 0u && e.cmres.old_generation_retained == 0u,
          "UNKNOWN result never claims success or candidate activation");
    /* The git commit is authoritative and already exists at this point. */
    lvmps_diag_clear(&d);
    CHECK(lvmps_git_resolve(e.u.kernel_repo, "refs/heads/main", &oid, &d) == LV_OK, "git ref exists after commit");
    /* status must finalize from git; candidate becomes active only now. */
    memset(&st, 0, sizeof(st));
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->status(e.u.upd, &st, &d);
    CHECK(err == LV_OK, "status after unknown succeeds");
    CHECK(st.state == (uint32_t)LV_UPDATE_COMMITTED && st.candidate_rules_active == 1u &&
          st.new_generation == 1u && st.active_generation_after == 1u,
          "status finalizes authoritative commit (COMMITTED, rules active, gen 1)");
    memset(&gen, 0, sizeof(gen));
    CHECK(lvmps_update_service_ops_v1()->get_active_generation(e.u.upd, &gen, &d) == LV_OK &&
          gen.generation == 1u && gen.state == (uint32_t)LV_UPDATE_GEN_ACTIVE, "active generation is 1");
    m10a1_env_fini(&e);
    return 1;
}

typedef struct commit_arg {
    lv_update *u;
    lv_update_commit_request req;
    lv_update_commit_result res;
    lv_diag diag;
    lv_err err;
    pthread_barrier_t *bar;
} commit_arg;

static void *commit_thread(void *p)
{
    commit_arg *a = (commit_arg *)p;
    (void)pthread_barrier_wait(a->bar);
    lvmps_diag_clear(&a->diag);
    a->err = lvmps_update_service_ops_v1()->commit(a->u, &a->req, &a->res, &a->diag);
    return NULL;
}

/* Two independent update services share one real store handle and one kernel
 * git repo (same-process dual writers). update_service serializes only the
 * store's borrowed binding read (get_binding reuses per-handle caches and is
 * not internally locked); git commit CAS and commit state remain concurrent. */
static int dual_writer(void)
{
    m10a1_env e; lv_update *u1, *u2 = NULL; lv_update_config cfg2; lv_diag d; lv_err err;
    lv_update_attempt attA, attB; lv_update_commit_request reqA, reqB;
    commit_arg ca, cb; pthread_t ta, tb; pthread_barrier_t bar;
    lv_update_attempt st; lv_update_generation gen; lv_update_generation gl[4]; uint32_t gcount = 0u;
    int okA, okB;
    if (!m10a1_env_ready(&e, "a1dual", "loader_ok.so")) return 0;
    u1 = e.u.upd;
    if ((lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d) != LV_OK) return m6cu_fail("dual A A1", &d);
    if (!m10a1_check_a2_a3(&e)) return 0;
    attA = e.att;
    m10a1_fill_commit_request(&e, 0u, 1u, M6CU_KERNEL_AUTH_REF);
    reqA = e.cmr;
    /* Open a second independent update handle after attempt 1 exists so its
     * attempt ids do not collide, then drive it to CHECKED on the same repo. */
    memset(&cfg2, 0, sizeof(cfg2)); cfg2 = e.u.cfg;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->open(NULL, &cfg2, &u2, &d);
    if (err != LV_OK || u2 == NULL) return m6cu_fail("second update open", &d);
    e.u.upd = u2;
    if (!m10a1_stage_compat_a0(&e)) return 0;
    if ((lv_err)m10a1_run_a1(&e, 4096u, 65536u, 8u, &d) != LV_OK) return m6cu_fail("dual B A1", &d);
    if (!m10a1_check_a2_a3(&e)) return 0;
    attB = e.att;
    m10a1_fill_commit_request(&e, 0u, 1u, M6CU_KERNEL_AUTH_REF);
    reqB = e.cmr;
    CHECK(attA.attempt_id != attB.attempt_id, "two independent attempt ids");
    e.u.upd = u1; e.att = attA;

    memset(&ca, 0, sizeof(ca)); memset(&cb, 0, sizeof(cb));
    ca.u = u1; ca.req = reqA; cb.u = u2; cb.req = reqB;
    CHECK(pthread_barrier_init(&bar, NULL, 3u) == 0, "barrier init");
    ca.bar = &bar; cb.bar = &bar;
    CHECK(pthread_create(&ta, NULL, commit_thread, &ca) == 0, "thread A");
    CHECK(pthread_create(&tb, NULL, commit_thread, &cb) == 0, "thread B");
    (void)pthread_barrier_wait(&bar);
    (void)pthread_join(ta, NULL); (void)pthread_join(tb, NULL);
    (void)pthread_barrier_destroy(&bar);
    okA = ca.err == LV_OK; okB = cb.err == LV_OK;
    if (okA == okB) {
        fprintf(stderr, "FAIL dual writer: okA=%d okB=%d errA=%s errB=%s\n",
                okA, okB, lvmps_err_name(ca.err), lvmps_err_name(cb.err));
        return 0;
    }
    {
        commit_arg *win = okA ? &ca : &cb;
        commit_arg *lose = okA ? &cb : &ca;
        CHECK(win->res.state == (uint32_t)LV_UPDATE_COMMITTED &&
              win->res.candidate_rules_active == 1u && win->res.new_generation == 1u &&
              win->res.old_generation == 0u && win->res.commit_ref != NULL, "winner committed gen 1");
        CHECK(lose->err != LV_OK && lose->res.candidate_rules_active == 0u &&
              lose->res.state != (uint32_t)LV_UPDATE_COMMITTED &&
              lose->diag.detail != NULL, "loser failed named, never claimed commit");
        CHECK(lose->err == LV_E_CONSTRAINT_CHANGED || lose->err == LV_E_STALE_HANDLE ||
              lose->err == LV_E_OUT_OF_SCOPE, "loser mapped to stale/CAS/candidate-active conflict");
        lvmps_diag_clear(&d);
        err = lvmps_update_service_ops_v1()->status(lose->u, &st, &d);
        CHECK(err == LV_OK || err == LV_E_STALE_HANDLE, "loser status readable");
        if (err == LV_OK) {
            CHECK(st.state != (uint32_t)LV_UPDATE_COMMITTED && st.candidate_rules_active == 0u,
                  "loser status never COMMITTED/active");
        }
    }
    {
        lv_update *win_u = okA ? u1 : u2;
        lvmps_diag_clear(&d);
        CHECK(lvmps_update_service_ops_v1()->get_active_generation(win_u, &gen, &d) == LV_OK &&
              gen.generation == 1u && gen.state == (uint32_t)LV_UPDATE_GEN_ACTIVE, "active gen 1 after race");
        CHECK(lvmps_update_service_ops_v1()->list_generations(win_u, gl, 4u, &gcount, &d) == LV_OK &&
              gcount == 1u, "exactly one generation record after race (loser published none)");
    }
    lvmps_diag_clear(&d);
    (void)lvmps_update_service_ops_v1()->close(u2, &d);
    e.u.upd = u1;
    m10a1_env_fini(&e);
    return 1;
}

int main(void)
{
    if (!unknown_injection("attempts/")) return 1;
    if (!unknown_injection("generations/")) return 1;
    if (!dual_writer()) return 1;
    printf("m10_a1_unknown_test: PASS\n");
    return 0;
}

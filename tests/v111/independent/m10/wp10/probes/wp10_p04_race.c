/* M10 WP-10 P04: concurrency linearizability probes (pthreads, real service).
 * Exactly one acquirer wins; exactly one same-generation transfer begin wins;
 * exactly one receiver confirm wins; old owner has no successful write after
 * confirm; END RELEASE vs late unknown-effect add never loses the obligation. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <lvmps/kernel/ownership.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sched.h>
#include <time.h>
#include <string.h>

static m10_ctx g;

typedef struct acq_arg {
    wp10_env *e; lv_op_id op; lv_ownership_owner owner; lv_cell_id actor; uint64_t actor_hash;
    uint64_t object; pthread_barrier_t *bar;
    lv_err rc; lv_diag diag; lv_ownership_record rec;
} acq_arg;
static void *acq_thread(void *vp)
{
    acq_arg *a = (acq_arg *)vp; lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    lv_ownership_acquire_request ar = wp10_acq(a->op, a->actor, a->actor_hash, a->object, 1u,
        LV_OWNERSHIP_DIM_RESOURCE, a->owner, zp);
    memset(&a->diag, 0, sizeof(a->diag)); memset(&a->rec, 0, sizeof(a->rec));
    (void)pthread_barrier_wait(a->bar);
    a->rc = a->e->ops->acquire(a->e->own, &ar, &a->rec, &a->diag);
    return NULL;
}

typedef struct begin_arg {
    wp10_env *e; lv_op_id op; lv_ownership_owner receiver; uint64_t object; pthread_barrier_t *bar;
    lv_err rc; lv_diag diag; lv_ownership_transfer tr;
} begin_arg;
static void *begin_thread(void *vp)
{
    begin_arg *a = (begin_arg *)vp;
    lv_ownership_transfer_request tq = wp10_tbegin(a->op, a->e->c1, wp10_hash_cell(a->e->c1),
        a->object, 1u, LV_OWNERSHIP_DIM_RESOURCE, 1u, a->receiver);
    memset(&a->diag, 0, sizeof(a->diag)); memset(&a->tr, 0, sizeof(a->tr));
    (void)pthread_barrier_wait(a->bar);
    a->rc = a->e->ops->transfer_begin(a->e->own, &tq, &a->tr, &a->diag);
    return NULL;
}

typedef struct confirm_arg {
    wp10_env *e; lv_op_id op; uint64_t tid; uint64_t expected; pthread_barrier_t *bar;
    lv_err rc; lv_diag diag; lv_ownership_transfer tr; lv_ownership_record rec;
} confirm_arg;
static void *confirm_thread(void *vp)
{
    confirm_arg *a = (confirm_arg *)vp;
    lv_ownership_transfer_confirm_request cq = wp10_tconfirm(a->op, a->e->c2, wp10_hash_cell(a->e->c2),
        a->tid, a->expected, 1u, NULL, 0u);
    memset(&a->diag, 0, sizeof(a->diag)); memset(&a->tr, 0, sizeof(a->tr)); memset(&a->rec, 0, sizeof(a->rec));
    (void)pthread_barrier_wait(a->bar);
    a->rc = a->e->ops->transfer_confirm(a->e->own, &cq, &a->tr, &a->rec, &a->diag);
    return NULL;
}

typedef struct endadd_arg {
    wp10_env *e; lv_op_id op; uint64_t object; int do_add; long delay_ns; pthread_barrier_t *bar;
    lv_err rc; lv_diag diag; lv_ownership_record rec; lv_ownership_transfer tr;
    lv_ownership_obligation ob;
} endadd_arg;
static void *endadd_thread(void *vp)
{
    endadd_arg *a = (endadd_arg *)vp;
    memset(&a->diag, 0, sizeof(a->diag)); memset(&a->rec, 0, sizeof(a->rec));
    memset(&a->tr, 0, sizeof(a->tr)); memset(&a->ob, 0, sizeof(a->ob));
    (void)pthread_barrier_wait(a->bar);
    if (a->delay_ns > 0) { struct timespec ts; ts.tv_sec = 0; ts.tv_nsec = a->delay_ns; nanosleep(&ts, NULL); }
    if (a->do_add) {
        lv_ownership_obligation_add_request oa = wp10_oadd(a->op, a->e->c1, wp10_hash_cell(a->e->c1),
            a->object, 1u, LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0xD00Du + a->object);
        a->rc = a->e->ops->obligation_add(a->e->own, &oa, &a->ob, &a->diag);
    } else {
        lv_ownership_end_request er = wp10_end(a->op, a->e->c1, wp10_hash_cell(a->e->c1), a->object, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 1u, wp10_owner_cell(a->e->c1));
        a->rc = a->e->ops->end(a->e->own, &er, &a->rec, &a->tr, &a->diag);
    }
    return NULL;
}

typedef struct cw_arg { wp10_env *e; lv_op_id op; uint64_t object; atomic_int *go; atomic_int *confirmed; lv_err rc; } cw_arg;
static void *confirm_race_thread(void *vp)
{
    cw_arg *a = (cw_arg *)vp; lv_ownership_transfer_confirm_request cq;
    lv_ownership_transfer tr; lv_ownership_record rec; lv_diag d;
    while (!atomic_load_explicit(a->go, memory_order_acquire)) sched_yield();
    memset(&tr, 0, sizeof(tr)); memset(&rec, 0, sizeof(rec)); memset(&d, 0, sizeof(d));
    { lv_ownership_key k = wp10_key(a->object, 1u, LV_OWNERSHIP_DIM_RESOURCE); lv_ownership_record cur;
      lv_diag gd; memset(&gd, 0, sizeof(gd)); int grc = (int)a->e->ops->get(a->e->own, &k, &cur, &gd);
      if (grc != LV_OK) { a->rc = (lv_err)grc; atomic_store_explicit(a->confirmed, 1, memory_order_release); return NULL; }
      cq = wp10_tconfirm(a->op, a->e->c2, wp10_hash_cell(a->e->c2), cur.pending_transfer_id, 1u, 1u, NULL, 0u); }
    a->rc = a->e->ops->transfer_confirm(a->e->own, &cq, &tr, &rec, &d);
    atomic_store_explicit(a->confirmed, 1, memory_order_release);
    return NULL;
}

static void race_acquire(wp10_env *e)
{
    enum { N = 8 }; pthread_t th[N]; acq_arg a[N]; pthread_barrier_t bar; int i, wins = 0, named = 0;
    lv_ownership_record r; lv_diag d; lv_ownership_stats before, after;
    (void)pthread_barrier_init(&bar, NULL, N);
    memset(&before, 0, sizeof(before)); before.struct_size = (uint32_t)sizeof(before); memset(&d, 0, sizeof(d));
    (void)e->ops->stats(e->own, &before, &d);
    for (i = 0; i < N; i++) {
        memset(&a[i], 0, sizeof(a[i])); a[i].e = e; (void)wp10_op(e, &a[i].op);
        { char tag[32]; snprintf(tag, sizeof(tag), "acq-racer-%d", i); a[i].owner = wp10_owner_logical(tag); }
        a[i].actor = e->c1; a[i].actor_hash = a[i].owner.owner_id_hash; a[i].object = 8001u; a[i].bar = &bar;
        (void)pthread_create(&th[i], NULL, acq_thread, &a[i]);
    }
    for (i = 0; i < N; i++) (void)pthread_join(th[i], NULL);
    for (i = 0; i < N; i++) {
        if (a[i].rc == LV_OK && a[i].rec.record_id != 0u) wins++;
        else if (a[i].rc == LV_E_OWNER_MISMATCH && a[i].diag.reason == LV_REASON_OWNER_MISMATCH &&
                 a[i].diag.detail != NULL && strcmp(a[i].diag.detail, "ownership.dual_owner") == 0) named++;
    }
    m10_check(&g, "race.acquire_same_key_exactly_one_winner", wins == 1 && named == N - 1, "wins=%d named=%d", wins, named);
    memset(&r, 0, sizeof(r)); memset(&d, 0, sizeof(d));
    { lv_ownership_key k = wp10_key(8001u, 1u, LV_OWNERSHIP_DIM_RESOURCE); (void)e->ops->get(e->own, &k, &r, &d); }
    { int match = 0; for (i = 0; i < N; i++) if (a[i].rc == LV_OK && r.owner.owner_id_hash == a[i].owner.owner_id_hash &&
          r.owner.kind == a[i].owner.kind) match = 1;
      m10_check(&g, "race.acquire_final_record_matches_unique_winner", match == 1 && r.ownership_generation == 1u &&
                r.state == LV_OWNERSHIP_STATE_HELD, "match=%d gen=%llu", match, (unsigned long long)r.ownership_generation); }
    memset(&after, 0, sizeof(after)); after.struct_size = (uint32_t)sizeof(after); memset(&d, 0, sizeof(d));
    (void)e->ops->stats(e->own, &after, &d);
    m10_check(&g, "race.acquire_delta_one_record_owner_rejects", after.objects == before.objects + 1u &&
              after.owner_rejects == before.owner_rejects + (uint64_t)(N - 1), "objects_delta=%llu owner_rej_delta=%llu",
              (unsigned long long)(after.objects - before.objects),
              (unsigned long long)(after.owner_rejects - before.owner_rejects));
    (void)pthread_barrier_destroy(&bar);
}

static void race_begin_and_confirm(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc; lv_ownership_record r; lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    wp10_op(e, &op);
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 8003u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d));
      rc = e->ops->acquire(e->own, &ar, NULL, &d); }
    m10_check(&g, "race.begin_setup", rc == LV_OK, "rc=%d", (int)rc);
    {
        enum { N = 7 }; pthread_t th[N]; begin_arg a[N]; pthread_barrier_t bar; int i, wins = 0, named = 0;
        uint64_t win_tid = 0u; lv_ownership_owner win_recv; memset(&win_recv, 0, sizeof(win_recv));
        (void)pthread_barrier_init(&bar, NULL, N);
        for (i = 0; i < N; i++) {
            char tag[32]; memset(&a[i], 0, sizeof(a[i])); a[i].e = e; (void)wp10_op(e, &a[i].op);
            snprintf(tag, sizeof(tag), "begin-recv-%d", i); a[i].receiver = wp10_owner_logical(tag);
            a[i].object = 8003u; a[i].bar = &bar;
            (void)pthread_create(&th[i], NULL, begin_thread, &a[i]);
        }
        for (i = 0; i < N; i++) (void)pthread_join(th[i], NULL);
        for (i = 0; i < N; i++) {
            if (a[i].rc == LV_OK && a[i].tr.transfer_id != 0u) { wins++; win_tid = a[i].tr.transfer_id; win_recv = a[i].receiver; }
            else if (a[i].rc == LV_E_NOT_READY && a[i].diag.detail != NULL &&
                     strcmp(a[i].diag.detail, "ownership.transfer_state") == 0) named++;
        }
        m10_check(&g, "race.begin_same_generation_exactly_one_winner", wins == 1 && named == N - 1 && win_tid != 0u,
                  "wins=%d named=%d tid=%llu", wins, named, (unsigned long long)win_tid);
        memset(&r, 0, sizeof(r)); memset(&d, 0, sizeof(d));
        { lv_ownership_key k = wp10_key(8003u, 1u, LV_OWNERSHIP_DIM_RESOURCE); (void)e->ops->get(e->own, &k, &r, &d); }
        m10_check(&g, "race.begin_final_record_single_pending_winner", r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
                  r.pending_transfer_id == win_tid && wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u,
                  "state=%u pending=%llu", r.state, (unsigned long long)r.pending_transfer_id);
        /* cancel the winner through the winning receiver identity */
        memset(&d, 0, sizeof(d));
        { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, win_recv.owner_id_hash,
              win_tid, 1u, 0u, NULL, 0u);
          rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d); }
        m10_check(&g, "race.begin_winner_receiver_can_cancel", rc == LV_OK, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        (void)pthread_barrier_destroy(&bar);
    }
    /* concurrent confirm on one pending transfer: exactly one receiver confirmation succeeds */
    {
        enum { N = 6 }; pthread_t th[N]; confirm_arg a[N]; pthread_barrier_t bar; int i, wins = 0, named = 0, other = 0;
        uint64_t tid = 0u;
        { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 8002u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d));
          rc = e->ops->acquire(e->own, &ar, NULL, &d); }
        { lv_ownership_transfer tr; memset(&tr, 0, sizeof(tr)); memset(&d, 0, sizeof(d));
          lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 8002u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
          rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); tid = tr.transfer_id; }
        m10_check(&g, "race.confirm_setup_pending", rc == LV_OK && tid != 0u, "rc=%d", (int)rc);
        (void)pthread_barrier_init(&bar, NULL, N);
        for (i = 0; i < N; i++) { memset(&a[i], 0, sizeof(a[i])); a[i].e = e; (void)wp10_op(e, &a[i].op);
            a[i].tid = tid; a[i].expected = 1u; a[i].bar = &bar;
            (void)pthread_create(&th[i], NULL, confirm_thread, &a[i]); }
        for (i = 0; i < N; i++) (void)pthread_join(th[i], NULL);
        for (i = 0; i < N; i++) {
            if (a[i].rc == LV_OK && a[i].tr.state == LV_OWNERSHIP_TRANSFER_CONFIRMED && a[i].tr.new_ownership_generation == 2u) wins++;
            else if (a[i].rc == LV_E_NOT_READY && a[i].diag.detail != NULL &&
                     strcmp(a[i].diag.detail, "ownership.transfer_state") == 0) named++;
            else other++;
        }
        m10_check(&g, "race.confirm_same_transfer_exactly_one_success", wins == 1 && named == N - 1 && other == 0,
                  "wins=%d named=%d other=%d", wins, named, other);
        memset(&r, 0, sizeof(r)); memset(&d, 0, sizeof(d));
        { lv_ownership_key k = wp10_key(8002u, 1u, LV_OWNERSHIP_DIM_RESOURCE); (void)e->ops->get(e->own, &k, &r, &d); }
        m10_check(&g, "race.confirm_final_unique_owner_gen2", r.state == LV_OWNERSHIP_STATE_HELD &&
                  wp10_owner_eq(&r.owner, &c2) && r.ownership_generation == 2u && r.pending_transfer_id == 0u,
                  "state=%u owner_c2=%d gen=%llu", r.state, wp10_owner_eq(&r.owner, &c2), (unsigned long long)r.ownership_generation);
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 8002u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "race.confirm_old_owner_fails_after_concurrent_confirm", rc == LV_E_OWNER_MISMATCH, "rc=%d", (int)rc);
        (void)pthread_barrier_destroy(&bar);
    }
}

static void race_end_vs_late_unknown(wp10_env *e)
{
    enum { ROUNDS = 16 }; int rounds = 0, end_ok = 0, end_drain = 0, bad = 0;
    lv_diag d; lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    lv_ownership_owner c1 = wp10_owner_cell(e->c1);
    for (rounds = 0; rounds < ROUNDS; rounds++) {
        uint64_t obj = 8100u + (uint64_t)rounds; lv_op_id op; lv_err rc;
        pthread_t te, ta; endadd_arg ea, aa; pthread_barrier_t bar;
        wp10_op(e, &op);
        { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d));
          rc = e->ops->acquire(e->own, &ar, NULL, &d); }
        if (rc != LV_OK) { bad++; continue; }
        (void)pthread_barrier_init(&bar, NULL, 2);
        memset(&ea, 0, sizeof(ea)); memset(&aa, 0, sizeof(aa));
        ea.e = e; (void)wp10_op(e, &ea.op); ea.object = obj; ea.do_add = 0; ea.bar = &bar; ea.delay_ns = 0;
        aa.e = e; (void)wp10_op(e, &aa.op); aa.object = obj; aa.do_add = 1; aa.bar = &bar;
        aa.delay_ns = (rounds % 2 == 0) ? 200000L : 0L;
        (void)pthread_create(&te, NULL, endadd_thread, &ea);
        (void)pthread_create(&ta, NULL, endadd_thread, &aa);
        (void)pthread_join(te, NULL); (void)pthread_join(ta, NULL);
        (void)pthread_barrier_destroy(&bar);
        { lv_ownership_record r; lv_ownership_obligation oarr[2]; uint32_t cnt = 0u;
          lv_ownership_key k = wp10_key(obj, 1u, LV_OWNERSHIP_DIM_RESOURCE);
          memset(&r, 0, sizeof(r)); memset(oarr, 0, sizeof(oarr)); memset(&d, 0, sizeof(d));
          int grc = (int)e->ops->get(e->own, &k, &r, &d);
          int lrc = (int)e->ops->list_obligations(e->own, &k, oarr, 2u, &cnt, &d);
          int interleave_ok = 0;
          if (ea.rc == LV_OK && r.state == LV_OWNERSHIP_STATE_ENDED && aa.rc == LV_OK) { end_ok++; interleave_ok = 1; }
          if (ea.rc == LV_E_DRAINING && r.state == LV_OWNERSHIP_STATE_HELD && aa.rc == LV_OK) { end_drain++; interleave_ok = 1; }
          if (!(grc == LV_OK && lrc == LV_OK && cnt == 1u && r.unknown_effects == 1u &&
                oarr[0].kind == LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT && interleave_ok)) {
              bad++;
              m10_check(&g, "race.end_vs_add_round_invariant", 0, "round=%d end_rc=%d add_rc=%d state=%u unknown=%llu cnt=%u",
                        rounds, (int)ea.rc, (int)aa.rc, r.state, (unsigned long long)r.unknown_effects, cnt);
          }
          { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, r.ownership_generation);
            lv_diag wd; memset(&wd, 0, sizeof(wd));
            int wrc = (int)e->ops->check_write(e->own, &wc, NULL, &wd);
            int write_ok_expected = (r.state == LV_OWNERSHIP_STATE_HELD);
            if ((wrc == LV_OK) != write_ok_expected) { bad++; m10_check(&g, "race.end_vs_add_write_matches_state", 0, "round=%d state=%u wrc=%d", rounds, r.state, wrc); }
          }
        }
    }
    m10_check(&g, "race.end_vs_add_all_rounds_safe_obligation_never_lost", bad == 0 && end_ok + end_drain == ROUNDS,
              "rounds=%d bad=%d end_first=%d add_first=%d", ROUNDS, bad, end_ok, end_drain);
}

static void race_write_vs_confirm(wp10_env *e)
{
    enum { ITERS = 40, MAXSPIN = 2000000 }; int it; int violations = 0, confirm_fail = 0, final_fail = 0;
    lv_diag d; lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    for (it = 0; it < ITERS; it++) {
        uint64_t obj = 8200u + (uint64_t)it; lv_op_id op; lv_err rc;
        lv_ownership_transfer tr; pthread_t th; cw_arg a; atomic_int go, confirmed; int spins;
        wp10_op(e, &op);
        { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d));
          rc = e->ops->acquire(e->own, &ar, NULL, &d); }
        if (rc != LV_OK) { confirm_fail++; continue; }
        { memset(&tr, 0, sizeof(tr)); memset(&d, 0, sizeof(d));
          lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
          rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
        if (rc != LV_OK) { confirm_fail++; continue; }
        atomic_init(&go, 0); atomic_init(&confirmed, 0);
        memset(&a, 0, sizeof(a)); a.e = e; (void)wp10_op(e, &a.op); a.object = obj; a.go = &go; a.confirmed = &confirmed;
        (void)pthread_create(&th, NULL, confirm_race_thread, &a);
        atomic_store_explicit(&go, 1, memory_order_release);
        for (spins = 0; spins < MAXSPIN && !atomic_load_explicit(&confirmed, memory_order_acquire); spins++) {
            lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, 1u);
            lv_diag wd; memset(&wd, 0, sizeof(wd));
            int wrc = (int)e->ops->check_write(e->own, &wc, NULL, &wd);
            if (wrc == LV_OK && atomic_load_explicit(&confirmed, memory_order_acquire)) violations++;
        }
        (void)pthread_join(th, NULL);
        if (a.rc != LV_OK) confirm_fail++;
        { lv_diag wd; memset(&wd, 0, sizeof(wd));
          lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), obj, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u);
          if ((int)e->ops->check_write(e->own, &wc, NULL, &wd) == LV_OK) final_fail++;
          memset(&wd, 0, sizeof(wd));
          wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), obj, 1u, LV_OWNERSHIP_DIM_RESOURCE, 2u);
          if ((int)e->ops->check_write(e->own, &wc, NULL, &wd) != LV_OK) final_fail++; }
    }
    m10_check(&g, "race.old_owner_never_writes_after_confirm_linearization", violations == 0 && confirm_fail == 0 && final_fail == 0,
              "iters=%d violations=%d confirm_fail=%d final_fail=%d", ITERS, violations, confirm_fail, final_fail);
}

int main(void)
{
    wp10_env e; lv_err err;
    m10_init(&g, "M10-WP10-P04", "real-abi");
    err = wp10_env_start(&e, 1);
    if (err != LV_OK) { m10_blocked(&g, "environment.start", "wp10_env_start rc=%d", (int)err); return m10_finish(&g); }
    race_acquire(&e);
    race_begin_and_confirm(&e);
    race_end_vs_late_unknown(&e);
    race_write_vs_confirm(&e);
    wp10_env_stop(&e);
    return m10_finish(&g);
}

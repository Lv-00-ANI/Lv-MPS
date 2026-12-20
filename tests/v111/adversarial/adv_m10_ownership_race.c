/* M10 WP-10 ownership adversarial concurrency test.
 *
 * Real pthreads against one ownership service instance:
 *  A. N threads race acquire on the same key: exactly one owner, at most one
 *     success, all others fail named dual_owner.
 *  B. N receivers race transfer_begin from the same ownership generation and
 *     then race transfer_confirm: at most one begin and one confirm succeed;
 *     final owner is the winner's receiver at generation 2; the old owner
 *     immediately fails check_write; the unknown-effect obligation is handed
 *     to the receiver and remains counted.
 *  C. END RELEASE races with adding an UNKNOWN_EFFECT obligation: in every
 *     interleaving the obligation exists and unknown_effects stays counted
 *     (if END wins, the late obligation is recorded on the ENDED record; if
 *     add wins, END is rejected E_DRAINING with the record still HELD).
 */
#include "unit/m10_ownership_test_util.h"

#include <pthread.h>

#define RACE_N 8
#define RACE_ROUNDS 16

typedef struct rt_barrier {
    pthread_mutex_t m;
    pthread_cond_t c;
    int total;
    int count;
    int gen;
} rt_barrier;

static void rb_init(rt_barrier *b, int total)
{
    (void)pthread_mutex_init(&b->m, NULL);
    (void)pthread_cond_init(&b->c, NULL);
    b->total = total;
    b->count = 0;
    b->gen = 0;
}

static void rb_destroy(rt_barrier *b)
{
    (void)pthread_cond_destroy(&b->c);
    (void)pthread_mutex_destroy(&b->m);
}

static void rb_wait(rt_barrier *b)
{
    int g;
    (void)pthread_mutex_lock(&b->m);
    g = b->gen;
    b->count++;
    if (b->count == b->total) {
        b->count = 0;
        b->gen++;
        (void)pthread_cond_broadcast(&b->c);
    } else {
        while (b->gen == g) {
            (void)pthread_cond_wait(&b->c, &b->m);
        }
    }
    (void)pthread_mutex_unlock(&b->m);
}

typedef struct race_ctx {
    m10o_env *e;
    lv_cell_id cells[RACE_N];
    lv_ownership_owner owners[RACE_N];
    uint64_t hashes[RACE_N];
    rt_barrier bar;
    pthread_mutex_t share;
    int winner_idx;
    uint64_t winner_transfer_id;
    lv_ownership_owner winner_owner;
    uint64_t obligation_id;
} race_ctx;

typedef struct acq_arg {
    race_ctx *rc;
    int idx;
    lv_op_id op;
    lv_err err;
} acq_arg;

static void *acq_thread(void *p)
{
    acq_arg *a = (acq_arg *)p;
    race_ctx *rc = a->rc;
    lv_ownership_acquire_request req;
    lv_ownership_record rec;
    lv_diag diag;
    memset(&req, 0, sizeof(req));
    memset(&diag, 0, sizeof(diag));
    req.struct_size = (uint32_t)sizeof(req);
    req.op = a->op;
    req.actor = rc->cells[a->idx];
    req.actor_id_hash = rc->hashes[a->idx];
    req.object_id = 5000u;
    req.object_generation = 1u;
    req.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    req.owner = rc->owners[a->idx];
    rb_wait(&rc->bar);
    a->err = rc->e->ops->acquire(rc->e->own, &req, &rec, &diag);
    return NULL;
}

typedef struct tb_arg {
    race_ctx *rc;
    int idx; /* 1..RACE_N-1 receiver index */
    lv_op_id begin_op;
    lv_op_id confirm_op;
    lv_err begin_err;
    lv_err confirm_err;
    int began;
    lv_ownership_transfer confirm_out;
    lv_ownership_record rec_out;
} tb_arg;

static void *tbegin_thread(void *p)
{
    tb_arg *a = (tb_arg *)p;
    race_ctx *rc = a->rc;
    lv_ownership_transfer_request req;
    lv_ownership_transfer tr;
    lv_diag diag;
    memset(&req, 0, sizeof(req));
    memset(&tr, 0, sizeof(tr));
    memset(&diag, 0, sizeof(diag));
    req.struct_size = (uint32_t)sizeof(req);
    req.op = a->begin_op;
    req.actor = rc->cells[0];
    req.actor_id_hash = rc->hashes[0];
    req.object_id = 6000u;
    req.object_generation = 1u;
    req.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    req.expected_ownership_generation = 1u;
    req.receiver = rc->owners[a->idx];
    rb_wait(&rc->bar);
    a->begin_err = rc->e->ops->transfer_begin(rc->e->own, &req, &tr, &diag);
    a->began = a->begin_err == LV_OK ? 1 : 0;
    if (a->began != 0) {
        (void)pthread_mutex_lock(&rc->share);
        rc->winner_idx = a->idx;
        rc->winner_transfer_id = tr.transfer_id;
        rc->winner_owner = rc->owners[a->idx];
        (void)pthread_mutex_unlock(&rc->share);
    }
    rb_wait(&rc->bar);
    if (rc->winner_transfer_id != 0u) {
        lv_ownership_transfer_confirm_request cr;
        lv_ownership_resolution res[1];
        memset(&cr, 0, sizeof(cr));
        memset(res, 0, sizeof(res));
        cr.struct_size = (uint32_t)sizeof(cr);
        cr.op = a->confirm_op;
        cr.actor = rc->cells[a->idx];
        cr.actor_id_hash = rc->hashes[a->idx];
        cr.transfer_id = rc->winner_transfer_id;
        cr.expected_ownership_generation = 1u;
        cr.accept = 1u;
        res[0].struct_size = (uint32_t)sizeof(res[0]);
        res[0].obligation_id = rc->obligation_id;
        res[0].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER;
        res[0].new_responsible = rc->winner_owner;
        res[0].evidence = m10o_ev("race-receiver-accepts-unknown");
        cr.resolution_count = 1u;
        cr.resolutions = res;
        a->confirm_err = rc->e->ops->transfer_confirm(
            rc->e->own, &cr, &a->confirm_out, &a->rec_out, &diag);
    }
    return NULL;
}

typedef struct end_add_arg {
    race_ctx *rc;
    int idx;
    int is_add;
    uint64_t oid;
    lv_op_id op;
    lv_err err;
} end_add_arg;

static void *end_add_thread(void *p)
{
    end_add_arg *a = (end_add_arg *)p;
    race_ctx *rc = a->rc;
    lv_diag diag;
    memset(&diag, 0, sizeof(diag));
    rb_wait(&rc->bar);
    if (a->is_add != 0) {
        lv_ownership_obligation_add_request req;
        lv_ownership_obligation ob;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.op = a->op;
        req.actor = rc->cells[0];
        req.actor_id_hash = rc->hashes[0];
        req.object_id = a->oid;
        req.object_generation = 1u;
        req.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        req.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT;
        req.ref = 9000u + (uint64_t)a->idx;
        req.evidence = m10o_ev("race-late-unknown-effect");
        a->err = rc->e->ops->obligation_add(rc->e->own, &req, &ob, &diag);
    } else {
        lv_ownership_end_request req;
        lv_ownership_record rec;
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        req.op = a->op;
        req.actor = rc->cells[0];
        req.actor_id_hash = rc->hashes[0];
        req.object_id = a->oid;
        req.object_generation = 1u;
        req.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        req.action = (uint32_t)LV_OWNERSHIP_END_RELEASE;
        req.expected_ownership_generation = 1u;
        a->err = rc->e->ops->end(rc->e->own, &req, &rec, NULL, &diag);
    }
    return NULL;
}

int main(void)
{
    m10o_result r;
    m10o_env e;
    race_ctx rc;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    pthread_t th[RACE_N];
    acq_arg aargs[RACE_N];
    tb_arg bargs[RACE_N];
    end_add_arg eargs[2];
    pthread_t th2[2];
    int i;
    int k;
    int successes;
    int winner;
    lv_ownership_acquire_request areq;
    lv_ownership_record rec;
    lv_ownership_write_check cw;
    lv_ownership_key key;
    lv_ownership_obligation ob;
    lv_ownership_obligation_add_request oadd;
    lv_ownership_stats st;
    uint32_t n = 0u;

    memset(&r, 0, sizeof(r));
    memset(&rc, 0, sizeof(rc));
    memset(&zero, 0, sizeof(zero));
    err = m10o_start(&e, 1);
    if (err == LV_OK) {
        err = m10o_add_cell(&e, zero, &root);
    }
    if (err == LV_OK) {
        rc.cells[0] = root;
        for (i = 1; i < RACE_N && err == LV_OK; ++i) {
            err = m10o_add_cell(&e, root, &rc.cells[i]);
        }
    }
    err = err == LV_OK ? m10o_open_ex(&e, 64u, 128u, 128u, NULL, NULL,
                                      (uint32_t)LV_AT0_CONTEXT, 0u, NULL)
                       : err;
    m10o_check(&r, "race_env_ready", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_race");
    }
    rc.e = &e;
    (void)pthread_mutex_init(&rc.share, NULL);
    for (i = 0; i < RACE_N; ++i) {
        rc.owners[i] = m10o_owner_cell(rc.cells[i]);
        rc.hashes[i] = m10o_hash_cell(rc.cells[i]);
    }

    /* ---------- A: acquisition race ---------- */
    rb_init(&rc.bar, RACE_N);
    for (i = 0; i < RACE_N; ++i) {
        memset(&aargs[i], 0, sizeof(aargs[i]));
        aargs[i].rc = &rc;
        aargs[i].idx = i;
        (void)m10o_op(&e, &aargs[i].op);
        (void)pthread_create(&th[i], NULL, acq_thread, &aargs[i]);
    }
    for (i = 0; i < RACE_N; ++i) {
        (void)pthread_join(th[i], NULL);
    }
    successes = 0;
    winner = -1;
    for (i = 0; i < RACE_N; ++i) {
        if (aargs[i].err == LV_OK) {
            successes++;
            winner = i;
        } else if (aargs[i].err != LV_E_OWNER_MISMATCH) {
            successes = 1000;
        }
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 5000u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "acquire_race_exactly_one_owner",
               successes == 1 && winner >= 0 && err == LV_OK &&
                   rec.owner.cell.instance == rc.cells[winner].instance &&
                   rec.owner.cell.generation == rc.cells[winner].generation &&
                   rec.ownership_generation == 1u,
               "successes=%d winner=%d err=%s", successes, winner,
               lvmps_err_name(err));
    rb_destroy(&rc.bar);

    /* ---------- B: begin race + confirm race ---------- */
    memset(&areq, 0, sizeof(areq));
    areq.struct_size = (uint32_t)sizeof(areq);
    (void)m10o_op(&e, &areq.op);
    areq.actor = rc.cells[0];
    areq.actor_id_hash = rc.hashes[0];
    areq.object_id = 6000u;
    areq.object_generation = 1u;
    areq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    areq.owner = rc.owners[0];
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    memset(&oadd, 0, sizeof(oadd));
    oadd.struct_size = (uint32_t)sizeof(oadd);
    (void)m10o_op(&e, &oadd.op);
    oadd.actor = rc.cells[0];
    oadd.actor_id_hash = rc.hashes[0];
    oadd.object_id = 6000u;
    oadd.object_generation = 1u;
    oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT;
    oadd.ref = 6001u;
    oadd.evidence = m10o_ev("race-before-transfer");
    err = err == LV_OK ? e.ops->obligation_add(e.own, &oadd, &ob, &e.diag)
                       : err;
    m10o_check(&r, "transfer_race_setup",
               err == LV_OK && ob.obligation_id != 0u, "err=%s",
               lvmps_err_name(err));
    rc.obligation_id = ob.obligation_id;
    rc.winner_idx = -1;
    rc.winner_transfer_id = 0u;
    rb_init(&rc.bar, RACE_N - 1);
    for (i = 1; i < RACE_N; ++i) {
        memset(&bargs[i], 0, sizeof(bargs[i]));
        bargs[i].rc = &rc;
        bargs[i].idx = i;
        (void)m10o_op(&e, &bargs[i].begin_op);
        (void)m10o_op(&e, &bargs[i].confirm_op);
    }
    for (i = 1; i < RACE_N; ++i) {
        (void)pthread_create(&th[i - 1], NULL, tbegin_thread, &bargs[i]);
    }
    for (i = 1; i < RACE_N; ++i) {
        (void)pthread_join(th[i - 1], NULL);
    }
    {
        int begin_ok = 0;
        int confirm_ok = 0;
        int confirm_winner = -1;
        int bad = 0;
        for (i = 1; i < RACE_N; ++i) {
            if (bargs[i].began != 0) {
                begin_ok++;
            } else if (bargs[i].begin_err != LV_E_NOT_READY &&
                       bargs[i].begin_err != LV_E_CONSTRAINT_CHANGED) {
                bad = 1;
            }
            if (bargs[i].confirm_err == LV_OK) {
                confirm_ok++;
                confirm_winner = i;
            }
        }
        memset(&key, 0, sizeof(key));
        key.struct_size = (uint32_t)sizeof(key);
        key.object_id = 6000u;
        key.object_generation = 1u;
        key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        err = e.ops->get(e.own, &key, &rec, &e.diag);
        m10o_check(&r, "transfer_race_single_begin_single_confirm",
                   bad == 0 && begin_ok == 1 && confirm_ok == 1 &&
                       confirm_winner == rc.winner_idx && err == LV_OK &&
                       rec.owner.cell.generation ==
                           rc.cells[confirm_winner].generation &&
                       rec.owner.cell.instance ==
                           rc.cells[confirm_winner].instance &&
                       rec.ownership_generation == 2u &&
                       rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                       rec.pending_transfer_id == 0u &&
                       rec.unknown_effects == 1u &&
                       rec.obligations_handed_over == 1u,
                   "begin=%d confirm=%d winner=%d shared=%d state=%u owner=%llu gen=%llu bad=%d",
                   begin_ok, confirm_ok, confirm_winner, rc.winner_idx,
                   rec.state, (unsigned long long)rec.owner.cell.instance,
                   (unsigned long long)rec.ownership_generation, bad);
        cw = (lv_ownership_write_check){0};
        cw.struct_size = (uint32_t)sizeof(cw);
        (void)m10o_op(&e, &cw.op);
        cw.actor = rc.cells[0];
        cw.actor_id_hash = rc.hashes[0];
        cw.object_id = 6000u;
        cw.object_generation = 1u;
        cw.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        cw.ownership_generation = 1u;
        err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
        m10o_check(&r, "transfer_race_old_owner_immediately_loses_write",
                   err == LV_E_OWNER_MISMATCH &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
                   "err=%s", lvmps_err_name(err));
        cw.actor = rc.cells[confirm_winner];
        cw.actor_id_hash = rc.hashes[confirm_winner];
        cw.ownership_generation = 2u;
        err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
        m10o_check(&r, "transfer_race_winner_can_write_new_generation",
                   err == LV_OK, "err=%s", lvmps_err_name(err));
        err = e.ops->list_obligations(e.own, &key, &ob, 4u, &n, &e.diag);
        m10o_check(&r, "transfer_race_unknown_responsibility_handed_to_winner",
                   err == LV_OK && n == 1u &&
                       ob.state ==
                           (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                       ob.responsible.cell.generation ==
                           rc.cells[confirm_winner].generation &&
                       ob.responsible.cell.instance ==
                           rc.cells[confirm_winner].instance &&
                       ob.kind ==
                           (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT,
                   "err=%s n=%u state=%u", lvmps_err_name(err), n, ob.state);
    }
    rb_destroy(&rc.bar);

    /* ---------- C: END RELEASE vs late UNKNOWN_EFFECT add ---------- */
    {
        int ok = 1;
        for (k = 0; k < RACE_ROUNDS && ok != 0; ++k) {
            memset(&areq, 0, sizeof(areq));
            areq.struct_size = (uint32_t)sizeof(areq);
            (void)m10o_op(&e, &areq.op);
            areq.actor = rc.cells[0];
            areq.actor_id_hash = rc.hashes[0];
            areq.object_id = 7000u + (uint64_t)k;
            areq.object_generation = 1u;
            areq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
            areq.owner = rc.owners[0];
            if (e.ops->acquire(e.own, &areq, NULL, &e.diag) != LV_OK) {
                ok = 0;
                break;
            }
            rb_init(&rc.bar, 2);
            memset(eargs, 0, sizeof(eargs));
            for (i = 0; i < 2; ++i) {
                eargs[i].rc = &rc;
                eargs[i].idx = k;
                eargs[i].oid = 7000u + (uint64_t)k;
                eargs[i].is_add = i;
                (void)m10o_op(&e, &eargs[i].op);
                (void)pthread_create(&th2[i], NULL, end_add_thread,
                                     &eargs[i]);
            }
            for (i = 0; i < 2; ++i) {
                (void)pthread_join(th2[i], NULL);
            }
            rb_destroy(&rc.bar);
            memset(&key, 0, sizeof(key));
            key.struct_size = (uint32_t)sizeof(key);
            key.object_id = 7000u + (uint64_t)k;
            key.object_generation = 1u;
            key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
            memset(&rec, 0, sizeof(rec));
            if (e.ops->get(e.own, &key, &rec, &e.diag) != LV_OK ||
                e.ops->list_obligations(e.own, &key, &ob, 4u, &n,
                                        &e.diag) != LV_OK) {
                ok = 0;
                break;
            }
            if (eargs[0].err == LV_OK) {
                /* END won: add must have landed after, on the ENDED record */
                if (rec.state != (uint32_t)LV_OWNERSHIP_STATE_ENDED ||
                    rec.obligations_open != 1u ||
                    rec.unknown_effects != 1u || n != 1u ||
                    ob.state !=
                        (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN ||
                    eargs[1].err != LV_OK) {
                    ok = 0;
                    break;
                }
            } else if (eargs[0].err == LV_E_DRAINING) {
                /* add won: END rejected, record still HELD and writable */
                if (rec.state != (uint32_t)LV_OWNERSHIP_STATE_HELD ||
                    rec.obligations_open != 1u ||
                    rec.unknown_effects != 1u || n != 1u ||
                    eargs[1].err != LV_OK) {
                    ok = 0;
                    break;
                }
            } else {
                ok = 0;
                break;
            }
        }
        m10o_check(&r, "end_vs_add_race_never_drops_unknown_responsibility",
                   ok != 0, "failed at round %d ok=%d", k, ok);
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.own, &st, &e.diag);
    m10o_check(&r, "race_stats_single_owner_counts",
               err == LV_OK && st.objects == 2u + RACE_ROUNDS &&
                   st.unknown_effects == 1u + RACE_ROUNDS &&
                   st.obligations_open == RACE_ROUNDS,
               "err=%s objects=%llu unknown=%llu open=%llu",
               lvmps_err_name(err), (unsigned long long)st.objects,
               (unsigned long long)st.unknown_effects,
               (unsigned long long)st.obligations_open);

    (void)pthread_mutex_destroy(&rc.share);
    m10o_stop(&e);
    return m10o_finish(&r, "m10_ownership_race");
}

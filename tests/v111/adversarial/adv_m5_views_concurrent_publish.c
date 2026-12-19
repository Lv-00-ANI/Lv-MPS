/* M5.S adversarial: concurrent publish_view CAS. Four threads publish the
 * same desired round from the same expected_epoch; exactly one must win,
 * the others get E_CONSTRAINT_CHANGED/deps.epoch and the committed view is
 * exactly one consistent epoch. A subsequent stale-round publish is rejected
 * without advancing, then a correct round publishes epoch 2. */
#include "unit/m5_deps_test_util.h"

#include <pthread.h>

typedef struct pub_barrier {
    pthread_barrier_t bar;
} pub_barrier;

typedef struct pub_arg {
    pub_barrier *bar;
    m5_env *e;
    lv_cell_id cell;
    uint64_t expected_epoch;
    uint64_t expected_round;
    lv_view_publish_result res;
    lv_diag diag;
    lv_err err;
} pub_arg;

static void *pub_worker2(void *varg)
{
    pub_arg *t = (pub_arg *)varg;
    lv_view_publish_request req;
    pthread_barrier_wait(&t->bar->bar);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = t->cell;
    req.expected_epoch = t->expected_epoch;
    req.expected_round = t->expected_round;
    memset(&t->res, 0, sizeof(t->res));
    t->res.struct_size = (uint32_t)sizeof(t->res);
    lvmps_diag_clear(&t->diag);
    t->err = t->e->ops->publish_view(t->e->ops->ctx, &req, &t->res, &t->diag);
    return NULL;
}

int main(void)
{
    m5_env e;
    m5_result r = {0, 0};
    lv_cell_id p, c;
    lv_dep_edge ed;
    lv_dep_provider_publication pub;
    lv_dep_refresh_result rr;
    lv_view_info vi;
    lv_view_publish_result pr;
    lv_dep_change ch;
    pub_barrier bar;
    pub_arg args[4];
    pthread_t tids[4];
    int wins = 0;
    int pos = 0;
    int i;
    uint64_t first_round;
    lv_err err;

    if (m5_start_direct(&e, 32u, 16u, 16u) != LV_OK) {
        printf("FAIL setup\n");
        return 2;
    }
    if (m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &p) != LV_OK ||
        m5_add_cell(&e, (lv_cell_id){0, 0, 0}, &c) != LV_OK) {
        return 2;
    }
    m5_fill_pub(&pub, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                (uint32_t)LV_DEP_PROVIDER_DIRECT, p, 1u);
    m5_fill_edge(&ed, c, M5DU_REALM, "svc", "m5.proto", M5DU_PROTO_HASH,
                 (uint32_t)LV_DEP_EDGE_FLAG_REQUIRED);
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce", err == LV_OK, "err=%u", err);
    err = m5_declare(&e, &ed, NULL);
    m5_check(&r, "declare", err == LV_OK, "err=%u", err);
    err = m5_refresh_all(&e, &rr);
    first_round = rr.round;
    m5_check(&r, "refresh_round1", err == LV_OK && first_round != 0u,
             "err=%u round=%llu", err, (unsigned long long)first_round);
    if (pthread_barrier_init(&bar.bar, NULL, 4u) != 0) {
        return 2;
    }
    for (i = 0; i < 4; ++i) {
        memset(&args[i], 0, sizeof(args[i]));
        args[i].bar = &bar;
        args[i].e = &e;
        args[i].cell = c;
        args[i].expected_epoch = 0u;
        args[i].expected_round = 0u;
        if (pthread_create(&tids[i], NULL, pub_worker2, &args[i]) != 0) {
            return 2;
        }
    }
    for (i = 0; i < 4; ++i) {
        (void)pthread_join(tids[i], NULL);
    }
    (void)pthread_barrier_destroy(&bar.bar);
    for (i = 0; i < 4; ++i) {
        if (args[i].err == LV_OK && args[i].res.published == 1u) {
            wins += 1;
        } else if (args[i].err == LV_E_CONSTRAINT_CHANGED &&
                   args[i].diag.detail != NULL &&
                   strcmp(args[i].diag.detail, LVMPS_DEP_DETAIL_EPOCH) == 0) {
            pos += 1;
        }
    }
    m5_check(&r, "exactly_one_publish_wins",
             wins == 1 && pos == 3, "wins=%d epoch_rejects=%d", wins, pos);
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "one_consistent_epoch",
             err == LV_OK && vi.epoch == 1u && vi.committed_count == 1u &&
                 vi.committed_round == first_round &&
                 vi.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u epoch=%llu cc=%u cr=%llu st=%u", err,
             (unsigned long long)vi.epoch, vi.committed_count,
             (unsigned long long)vi.committed_round, vi.status);
    /* new desired round 2; publish with stale explicit round 1 is rejected */
    pub.provider_gen = 2u;
    err = m5_announce(&e, &pub, NULL);
    m5_check(&r, "announce_gen2", err == LV_OK, "err=%u", err);
    m5_fill_provider_change(&ch, M5DU_REALM, "svc", p, 2u);
    err = m5_refresh(&e, &ch, 1u, 0u, &rr, NULL, 0u);
    m5_check(&r, "refresh_round2", err == LV_OK && rr.round > first_round,
             "err=%u round=%llu", err, (unsigned long long)rr.round);
    err = m5_publish(&e, c, 1u, first_round, &pr);
    m5_check(&r, "stale_round_rejected",
             err == LV_E_CONSTRAINT_CHANGED && e.diag.detail != NULL &&
                 strcmp(e.diag.detail, LVMPS_DEP_DETAIL_ROUND) == 0,
             "err=%u detail=%s", err, m5_detail(&e));
    err = m5_get_view(&e, c, &vi);
    m5_check(&r, "stale_round_zero_change",
             err == LV_OK && vi.epoch == 1u && vi.committed_round == first_round,
             "err=%u epoch=%llu cr=%llu", err,
             (unsigned long long)vi.epoch,
             (unsigned long long)vi.committed_round);
    err = m5_publish(&e, c, 1u, rr.round, &pr);
    m5_check(&r, "correct_round_publishes_epoch2",
             err == LV_OK && pr.published == 1u && pr.new_epoch == 2u &&
                 pr.retired_added == 1u &&
                 pr.status == (uint32_t)LV_VIEW_STATUS_SATISFIED,
             "err=%u pub=%u epoch=%llu retired=%u", err, pr.published,
             (unsigned long long)pr.new_epoch, pr.retired_added);
    m5_stop(&e);
    return m5_finish(&r, "adv_m5_views_concurrent_publish");
}

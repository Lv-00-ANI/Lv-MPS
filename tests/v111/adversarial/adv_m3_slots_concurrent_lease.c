/* M3.B adversarial: concurrent acquire/release against a controller that
 * repeatedly unbinds (only when no lease is live) and rebinds the slot.
 * Invariants: unbind succeeds only at zero live leases; binding_gen strictly
 * increases and is never reused; every lease is issued for a live generation
 * with the bound provider and is released exactly once; the slot ends UNBOUND
 * with zero live leases.
 */
#include "unit/m3_slots_test_util.h"

#include <stdatomic.h>

#define ADV_WORKERS 3
#define ADV_WORK_ITERS 120
#define ADV_MAX_IDS 2048

typedef struct adv_shared {
    m3sh_env *e;
    uint64_t slot_id;
    lv_cell_id provider;
    lv_cell_id consumers[ADV_WORKERS];
    atomic_int stop;
    atomic_int workers_done;
    atomic_int fails;
    atomic_int acquires;
    atomic_int releases;
    pthread_mutex_t lock;
    uint64_t ids[ADV_MAX_IDS];
    int id_count;
    uint64_t max_gen;
    uint64_t total_binds;
} adv_shared;

static void adv_fail(adv_shared *s) {
    atomic_fetch_add(&s->fails, 1);
}

typedef struct adv_worker_arg {
    adv_shared *s;
    int idx;
} adv_worker_arg;

static void *adv_worker_main(void *arg) {
    adv_worker_arg *wa = (adv_worker_arg *)arg;
    adv_shared *s = wa->s;
    int idx = wa->idx;
    int k;
    for (k = 0; k < ADV_WORK_ITERS; ++k) {
        lv_slot_lease lease;
        lv_err err;
        memset(&lease, 0, sizeof(lease));
        err = m3sh_acquire(s->e, s->slot_id, s->consumers[idx], 0u, 0u, 0u,
                           &lease);
        if (err == LV_E_NOT_READY || err == LV_E_DRAINING ||
            err == LV_E_STALE_HANDLE) {
            continue; /* slot temporarily unbound / rebinding */
        }
        if (err != LV_OK) {
            adv_fail(s);
            continue;
        }
        if (lease.lease_id == 0u || lease.binding_gen == 0u ||
            lease.slot_id != s->slot_id ||
            !m3sh_cell_eq(lease.provider, s->provider) ||
            lease.provider_kind != (uint32_t)LV_PROVIDER_DIRECT) {
            adv_fail(s);
        }
        pthread_mutex_lock(&s->lock);
        if (s->id_count < ADV_MAX_IDS) {
            s->ids[s->id_count++] = lease.lease_id;
        } else {
            adv_fail(s);
        }
        if (lease.binding_gen > s->max_gen) {
            s->max_gen = lease.binding_gen;
        }
        pthread_mutex_unlock(&s->lock);
        atomic_fetch_add(&s->acquires, 1);
        err = s->e->slots->release(s->e->slots->ctx, &lease, &s->e->diag);
        if (err != LV_OK) {
            adv_fail(s);
        } else {
            atomic_fetch_add(&s->releases, 1);
        }
        if ((k % 8) == 0) {
            m3sh_sleep_us(50);
        }
    }
    return NULL;
}

static void *adv_controller_main(void *arg) {
    adv_shared *s = (adv_shared *)arg;
    int rounds = 0;
    while (!atomic_load(&s->stop) && rounds < 200) {
        lv_slot_binding before;
        lv_slot_binding after;
        lv_slot_unbind_request ub;
        lv_slot_binding ub_out;
        lv_err err;
        memset(&before, 0, sizeof(before));
        memset(&after, 0, sizeof(after));
        memset(&ub, 0, sizeof(ub));
        memset(&ub_out, 0, sizeof(ub_out));
        rounds++;
        err = s->e->slots->get_binding(s->e->slots->ctx, s->slot_id, &before,
                                       &s->e->diag);
        if (err != LV_OK) {
            adv_fail(s);
            break;
        }
        if (before.state != (uint32_t)LV_SLOT_STATE_BOUND) {
            m3sh_sleep_us(50);
            continue;
        }
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = s->slot_id;
        ub.expected_binding_gen = before.binding_gen;
        ub.op = m3sh_op((uint64_t)(5000 + rounds));
        ub.actor = s->consumers[0];
        err = s->e->slots->unbind(s->e->slots->ctx, &ub, &ub_out, &s->e->diag);
        if (err == LV_E_DRAINING) {
            m3sh_sleep_us(30);
            continue; /* live leases: retry later */
        }
        if (err != LV_OK) {
            adv_fail(s);
            break;
        }
        if (ub_out.state != (uint32_t)LV_SLOT_STATE_UNBOUND ||
            ub_out.binding_gen != before.binding_gen ||
            ub_out.lease_count != 0u || ub_out.provider_kind != 0u) {
            adv_fail(s);
        }
        err = m3sh_bind(s->e, s->slot_id, s->provider,
                        (uint32_t)LV_PROVIDER_DIRECT,
                        (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                        before.slot_epoch, m3sh_op((uint64_t)(6000 + rounds)),
                        &after);
        if (err != LV_OK) {
            adv_fail(s);
            break;
        }
        if (after.binding_gen != before.binding_gen + 1u ||
            after.slot_epoch != before.slot_epoch + 1u ||
            !m3sh_cell_eq(after.provider, s->provider)) {
            adv_fail(s);
        }
        pthread_mutex_lock(&s->lock);
        s->total_binds++;
        pthread_mutex_unlock(&s->lock);
        m3sh_sleep_us(20);
    }
    return NULL;
}

int main(void) {
    m3sh_env e;
    m3sh_result r;
    adv_shared s;
    lv_err err;
    lv_cell_id provider;
    lv_cell_id controller_cell;
    lv_slot_binding b;
    lv_slot_binding fin;
    lv_slots_stats st;
    pthread_t workers[ADV_WORKERS];
    pthread_t ctl;
    adv_worker_arg wargs[ADV_WORKERS];
    uint64_t slot_id = 0u;
    int i;
    int j;
    int dup = 0;

    memset(&r, 0, sizeof(r));
    memset(&s, 0, sizeof(s));
    memset(&b, 0, sizeof(b));
    memset(&fin, 0, sizeof(fin));
    memset(&st, 0, sizeof(st));
    err = m3sh_start(&e, 4u, 64u, 4u, 4u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "adv_m3_slots_concurrent_lease");
    }
    err = m3sh_make_cell(&e, &provider);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller_cell);
    }
    for (i = 0; i < ADV_WORKERS && err == LV_OK; ++i) {
        err = m3sh_make_cell(&e, &s.consumers[i]);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = m3sh_setup_direct(&e, "svc.adv.concurrent", provider, &slot_id, &b);
    m3sh_check(&r, "setup", err == LV_OK && b.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));

    s.e = &e;
    s.slot_id = slot_id;
    s.provider = provider;
    atomic_init(&s.stop, 0);
    atomic_init(&s.workers_done, 0);
    atomic_init(&s.fails, 0);
    atomic_init(&s.acquires, 0);
    atomic_init(&s.releases, 0);
    atomic_init(&s.max_gen, 1u);
    atomic_init(&s.total_binds, 1u);
    pthread_mutex_init(&s.lock, NULL);

    (void)pthread_create(&ctl, NULL, adv_controller_main, &s);
    for (i = 0; i < ADV_WORKERS; ++i) {
        wargs[i].s = &s;
        wargs[i].idx = i;
        (void)pthread_create(&workers[i], NULL, adv_worker_main, &wargs[i]);
    }
    for (i = 0; i < ADV_WORKERS; ++i) {
        (void)pthread_join(workers[i], NULL);
    }
    atomic_store(&s.stop, 1);
    (void)pthread_join(ctl, NULL);
    (void)controller_cell;

    /* Drain the final binding (no workers remain). */
    {
        int tries;
        for (tries = 0; tries < 8; ++tries) {
            lv_slot_binding cur;
            memset(&cur, 0, sizeof(cur));
            if (e.slots->get_binding(e.slots->ctx, slot_id, &cur, &e.diag) !=
                LV_OK) {
                break;
            }
            if (cur.state == (uint32_t)LV_SLOT_STATE_UNBOUND) {
                break;
            }
            {
                lv_slot_unbind_request ub;
                lv_slot_binding ubo;
                memset(&ub, 0, sizeof(ub));
                memset(&ubo, 0, sizeof(ubo));
                ub.struct_size = (uint32_t)sizeof(ub);
                ub.slot_id = slot_id;
                ub.op = m3sh_op((uint64_t)(9000 + tries));
                ub.actor = s.consumers[0];
                if (e.slots->unbind(e.slots->ctx, &ub, &ubo, &e.diag) ==
                    LV_OK) {
                    break;
                }
            }
            m3sh_sleep_us(100);
        }
    }
    err = e.slots->get_binding(e.slots->ctx, slot_id, &fin, &e.diag);
    m3sh_check(&r, "final_state_unbound",
               err == LV_OK && fin.state == (uint32_t)LV_SLOT_STATE_UNBOUND &&
                   fin.lease_count == 0u && fin.provider_kind == 0u,
               "err=%s state=%u leases=%llu", lvmps_err_name(err), fin.state,
               (unsigned long long)fin.lease_count);
    m3sh_check(&r, "no_worker_failures", atomic_load(&s.fails) == 0,
               "fails=%d", atomic_load(&s.fails));
    m3sh_check(&r, "acquire_release_balance",
               atomic_load(&s.acquires) > 0 &&
                   atomic_load(&s.acquires) == atomic_load(&s.releases),
               "acquires=%d releases=%d", atomic_load(&s.acquires),
               atomic_load(&s.releases));
    m3sh_check(&r, "generations_monotonic",
               atomic_load(&s.total_binds) > 1u &&
                   atomic_load(&s.max_gen) <= atomic_load(&s.total_binds) &&
                   fin.binding_gen == atomic_load(&s.total_binds),
               "binds=%llu max_seen=%llu final_gen=%llu",
               (unsigned long long)atomic_load(&s.total_binds),
               (unsigned long long)atomic_load(&s.max_gen),
               (unsigned long long)fin.binding_gen);
    for (i = 0; i < s.id_count && !dup; ++i) {
        for (j = i + 1; j < s.id_count; ++j) {
            if (s.ids[i] == s.ids[j]) {
                dup = 1;
                break;
            }
        }
    }
    m3sh_check(&r, "lease_ids_unique", s.id_count > 0 && dup == 0,
               "count=%d dup=%d", s.id_count, dup);
    memset(&st, 0, sizeof(st));
    err = e.slots->stats(e.slots->ctx, &st, &e.diag);
    m3sh_check(&r, "stats",
               err == LV_OK && st.double_release_rejects == 0u &&
                   st.unbinds == atomic_load(&s.total_binds) &&
                   st.acquires == (uint64_t)atomic_load(&s.acquires) &&
                   st.releases == (uint64_t)atomic_load(&s.releases) &&
                   st.stale_binding_rejects == 0u,
               "err=%s unbinds=%llu binds=%llu acquires=%llu releases=%llu "
               "double=%llu",
               lvmps_err_name(err), (unsigned long long)st.unbinds,
               (unsigned long long)st.binds,
               (unsigned long long)st.acquires,
               (unsigned long long)st.releases,
               (unsigned long long)st.double_release_rejects);
    m3sh_stop(&e);
    return m3sh_finish(&r, "adv_m3_slots_concurrent_lease");
}

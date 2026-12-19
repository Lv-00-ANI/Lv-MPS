/* M3.B adversarial: fence and abort race on the same DRAINED handover.
 * Exactly one transition wins the busy window; the loser is rejected with
 * E_DRAINING and never applies a second publish. Invariants checked after
 * every race: the old binding generation is never current again, the current
 * slot binding matches the record's published/restored generation and
 * provider, and the open-admission state is BOUND with a usable lease.
 */
#include "unit/m3_slots_test_util.h"

#define ADV_RACE_ITERS 20

typedef struct race_ctx {
    m3sh_env *e;
    uint64_t handover_id;
    uint64_t op_seq;
    lv_cell_id actor;
    lv_err fence_ret;
    lv_err abort_ret;
} race_ctx;

static void *race_fence(void *arg) {
    race_ctx *c = (race_ctx *)arg;
    lv_handover_fence f;
    lv_handover_info info;
    memset(&f, 0, sizeof(f));
    memset(&info, 0, sizeof(info));
    f.struct_size = (uint32_t)sizeof(f);
    f.control = m3sh_ctl(m3sh_op(c->op_seq), c->actor);
    f.takeover_evidence = m3sh_ev(UINT64_C(0x7A4E));
    c->fence_ret = c->e->handover->fence(c->e->handover->ctx, c->handover_id,
                                         &f, &info, &c->e->diag);
    return NULL;
}

static void *race_abort(void *arg) {
    race_ctx *c = (race_ctx *)arg;
    lv_handover_abort a;
    lv_handover_info info;
    memset(&a, 0, sizeof(a));
    memset(&info, 0, sizeof(info));
    a.struct_size = (uint32_t)sizeof(a);
    a.control = m3sh_ctl(m3sh_op(c->op_seq + 1u), c->actor);
    a.reason = LV_REASON_NOT_READY;
    a.candidate_stopped_evidence = m3sh_ev(UINT64_C(0x5709));
    a.cleanup_evidence = m3sh_ev(UINT64_C(0xC1EA));
    c->abort_ret = c->e->handover->abort(c->e->handover->ctx, c->handover_id,
                                         &a, &info, &c->e->diag);
    return NULL;
}

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id controller;
    lv_cell_id consumer;
    int i;

    memset(&r, 0, sizeof(r));
    err = m3sh_start(&e, 32u, 64u, 8u, 32u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "adv_m3_handover_fence_abort_race");
    }
    err = m3sh_make_cell(&e, &controller);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));
    e.hooks.revalidate_sleep_us = 1500;

    for (i = 0; i < ADV_RACE_ITERS; ++i) {
        char key[64];
        lv_cell_id oldp;
        lv_cell_id cand;
        lv_slot_binding b;
        lv_slot_binding fb;
        lv_handover_info info;
        lv_handover_info cur;
        lv_slot_lease lease;
        race_ctx rc;
        pthread_t tf;
        pthread_t ta;
        uint64_t slot_id = 0u;
        uint64_t h_id;
        int ok;

        (void)snprintf(key, sizeof(key), "svc.adv.race.%d", i);
        memset(&b, 0, sizeof(b));
        memset(&fb, 0, sizeof(fb));
        memset(&info, 0, sizeof(info));
        memset(&cur, 0, sizeof(cur));
        memset(&lease, 0, sizeof(lease));
        memset(&rc, 0, sizeof(rc));
        if (m3sh_make_cell(&e, &oldp) != LV_OK ||
            m3sh_make_cell(&e, &cand) != LV_OK ||
            m3sh_setup_direct(&e, key, oldp, &slot_id, &b) != LV_OK ||
            m3sh_prepare(&e, &b, cand,
                         (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                         m3sh_op((uint64_t)(1000 + i * 10)), controller,
                         NULL, &info) != LV_OK) {
            m3sh_check(&r, "iteration_setup", 0, "iter=%d", i);
            break;
        }
        h_id = info.handover_id;
        if (m3sh_drain(&e, h_id, m3sh_op((uint64_t)(1001 + i * 10)),
                       controller, &info) != LV_OK ||
            info.phase != (uint32_t)LV_HANDOVER_PHASE_DRAINED) {
            m3sh_check(&r, "iteration_drain", 0, "iter=%d", i);
            break;
        }
        rc.e = &e;
        rc.handover_id = h_id;
        rc.op_seq = (uint64_t)(1002 + i * 10);
        rc.actor = controller;
        rc.fence_ret = LV_OK;
        rc.abort_ret = LV_OK;
        if ((i & 1) == 0) {
            (void)pthread_create(&tf, NULL, race_fence, &rc);
            m3sh_sleep_us(300);
            (void)pthread_create(&ta, NULL, race_abort, &rc);
        } else {
            (void)pthread_create(&ta, NULL, race_abort, &rc);
            m3sh_sleep_us(300);
            (void)pthread_create(&tf, NULL, race_fence, &rc);
        }
        (void)pthread_join(ta, NULL);
        (void)pthread_join(tf, NULL);

        ok = (rc.fence_ret == LV_OK || rc.abort_ret == LV_OK) &&
             e.handover->get(e.handover->ctx, h_id, &cur, &e.diag) == LV_OK &&
             e.slots->get_binding(e.slots->ctx, slot_id, &fb, &e.diag) ==
                 LV_OK &&
             fb.state == (uint32_t)LV_SLOT_STATE_BOUND &&
             fb.binding_gen != 1u;
        if (ok && rc.fence_ret == LV_OK && rc.abort_ret == LV_OK) {
            /* fence won, then abort ran against FENCED -> restored gen 3. */
            ok = cur.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                 cur.new_binding_gen == 2u &&
                 cur.restored_binding_gen == 3u && fb.binding_gen == 3u &&
                 m3sh_cell_eq(fb.provider, oldp) && fb.binding_flags == 0u;
        } else if (ok && rc.fence_ret == LV_OK) {
            /* fence won; abort lost the busy window -> FENCED trial state. */
            ok = rc.abort_ret == LV_E_DRAINING &&
                 cur.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                 cur.new_binding_gen == 2u && cur.restored_binding_gen == 0u &&
                 fb.binding_gen == 2u && m3sh_cell_eq(fb.provider, cand) &&
                 fb.binding_flags ==
                     (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY;
        } else if (ok) {
            /* abort won before fence -> old republished at gen 2. The fence
             * either lost the busy window (E_DRAINING) or arrived after the
             * handover was already ABORTED (E_NOT_READY/handover.phase). */
            ok = (rc.fence_ret == LV_E_DRAINING ||
                  rc.fence_ret == LV_E_NOT_READY) &&
                 cur.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                 cur.new_binding_gen == 0u &&
                 cur.restored_binding_gen == 2u && fb.binding_gen == 2u &&
                 m3sh_cell_eq(fb.provider, oldp) && fb.binding_flags == 0u;
        }
        if (ok) {
            /* The resulting generation is open for admission and usable. */
            ok = m3sh_acquire(&e, slot_id, consumer, 0u, fb.binding_gen, 0u,
                              &lease) == LV_OK &&
                 lease.binding_gen == fb.binding_gen &&
                 m3sh_cell_eq(lease.provider, fb.provider) &&
                 e.slots->release(e.slots->ctx, &lease, &e.diag) == LV_OK;
        }
        if (!ok) {
            m3sh_check(&r, "race_invariants", 0,
                       "iter=%d fence=%s abort=%s phase=%u gen=%llu "
                       "new=%llu restored=%llu",
                       i, lvmps_err_name(rc.fence_ret),
                       lvmps_err_name(rc.abort_ret), cur.phase,
                       (unsigned long long)fb.binding_gen,
                       (unsigned long long)cur.new_binding_gen,
                       (unsigned long long)cur.restored_binding_gen);
            break;
        }
    }
    if (i == ADV_RACE_ITERS) {
        m3sh_check(&r, "race_invariants", 1, "iterations=%d", i);
    }
    m3sh_stop(&e);
    return m3sh_finish(&r, "adv_m3_handover_fence_abort_race");
}

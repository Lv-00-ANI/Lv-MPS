/* M3.B handover unit: SERIALIZABLE baseline export/restore and REINIT_ONLY
 * state-loss path. state_export runs at drain (query + fill), the frozen
 * baseline digest is FNV-1a 64 over the exported bytes and export_baseline
 * follows lv_bytes_out semantics; state_restore runs at fence (target is the
 * candidate, abort_ctl zero) and again at abort (target is the old provider,
 * abort_ctl valid). An export failure fails drain without freezing a baseline
 * and can be retried. SERIALIZABLE -> REINIT_ONLY requires STATE_LOSS_ACK and
 * needs no state_restore at fence.
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id old1;
    lv_cell_id cand1;
    lv_cell_id old2;
    lv_cell_id cand2;
    lv_cell_id controller;
    lv_slot_binding b1;
    lv_slot_binding b2;
    lv_slot_binding cur;
    lv_handover_prepare p;
    lv_handover_info info;
    lv_handover_info info2;
    lv_bytes_out bout;
    uint8_t buf[8];
    uint64_t slot1 = 0u;
    uint64_t slot2 = 0u;
    uint64_t h1;
    uint64_t h2;
    uint64_t expect_digest;
    int detail_ok;

    memset(&r, 0, sizeof(r));
    memset(&b1, 0, sizeof(b1));
    memset(&b2, 0, sizeof(b2));
    memset(&cur, 0, sizeof(cur));
    memset(&info, 0, sizeof(info));
    memset(&info2, 0, sizeof(info2));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_handover_serializable_test");
    }
    err = m3sh_make_cell(&e, &old1);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &cand1);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &old2);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &cand2);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));
    expect_digest = (uint64_t)lvmps_fnv1a64("STATE-V1", 8u);

    /* ---- Slot 1: SERIALIZABLE handover, baseline freeze, abort restore ---- */
    err = m3sh_create_slot(&e, "svc.ser.a", "m3.demo", &slot1);
    if (err == LV_OK) {
        err = m3sh_bind(&e, slot1, old1, (uint32_t)LV_PROVIDER_DIRECT,
                        (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE, 0u,
                        m3sh_op(1u), &b1);
    }
    m3sh_check(&r, "setup_a", err == LV_OK && b1.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));
    err = m3sh_prepare(&e, &b1, cand1,
                       (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE,
                       m3sh_op(50u), controller, NULL, &info);
    h1 = info.handover_id;
    m3sh_check(&r, "prepare_a",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                   info.baseline_format == 1u &&
                   info.baseline_digest_algo ==
                       (uint64_t)LVMPS_HANDOVER_DIGEST_FNV1A64 &&
                   info.baseline_len == 0u,
               "err=%s phase=%u fmt=%llu", lvmps_err_name(err), info.phase,
               (unsigned long long)info.baseline_format);
    /* Baseline is not frozen before DRAINED. */
    memset(&bout, 0, sizeof(bout));
    bout.buf = buf;
    bout.cap = sizeof(buf);
    err = e.handover->export_baseline(e.handover->ctx, h1, &bout, &e.diag);
    m3sh_check(&r, "export_before_drained_not_ready",
               err == LV_E_NOT_READY && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_BASELINE) ==
                       0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    err = m3sh_drain(&e, h1, m3sh_op(51u), controller, &info);
    m3sh_check(&r, "drain_a",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
                   info.baseline_len == 8u && info.baseline_format == 1u &&
                   info.baseline_digest_algo ==
                       (uint64_t)LVMPS_HANDOVER_DIGEST_FNV1A64 &&
                   info.baseline_digest == expect_digest &&
                   e.hooks.export_calls == 2,
               "err=%s phase=%u len=%llu digest=%llx export_calls=%d",
               lvmps_err_name(err), info.phase,
               (unsigned long long)info.baseline_len,
               (unsigned long long)info.baseline_digest,
               e.hooks.export_calls);
    memset(&bout, 0, sizeof(bout));
    bout.buf = buf;
    bout.cap = 4u;
    err = e.handover->export_baseline(e.handover->ctx, h1, &bout, &e.diag);
    m3sh_check(&r, "export_short_buffer",
               err == LV_E_ARENA_FULL && bout.len == 8u &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_BASELINE) == 0,
               "err=%s len=%zu", lvmps_err_name(err), bout.len);
    memset(&bout, 0, sizeof(bout));
    bout.buf = NULL;
    bout.cap = 0u;
    err = e.handover->export_baseline(e.handover->ctx, h1, &bout, &e.diag);
    m3sh_check(&r, "export_query_size",
               err == LV_E_ARENA_FULL && bout.len == 8u, "err=%s len=%zu",
               lvmps_err_name(err), bout.len);
    memset(buf, 0, sizeof(buf));
    memset(&bout, 0, sizeof(bout));
    bout.buf = buf;
    bout.cap = sizeof(buf);
    err = e.handover->export_baseline(e.handover->ctx, h1, &bout, &e.diag);
    m3sh_check(&r, "export_bytes",
               err == LV_OK && bout.len == 8u &&
                   memcmp(buf, "STATE-V1", 8u) == 0,
               "err=%s len=%zu", lvmps_err_name(err), bout.len);

    err = m3sh_fence(&e, h1, m3sh_op(52u), controller, &info);
    m3sh_check(&r, "fence_a_restores_candidate",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   e.hooks.restore_calls == 1 &&
                   e.hooks.restore_phase[0] ==
                       (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
                   e.hooks.restore_abort_ctl_valid[0] == 0 &&
                   e.hooks.restore_len[0] == 8u &&
                   memcmp(e.hooks.restore_seen[0], "STATE-V1", 8u) == 0,
               "err=%s phase=%u restores=%d phase0=%u abortctl=%d len=%zu",
               lvmps_err_name(err), info.phase, e.hooks.restore_calls,
               e.hooks.restore_phase[0], e.hooks.restore_abort_ctl_valid[0],
               e.hooks.restore_len[0]);
    /* Abort at FENCED: restore the old provider from the frozen baseline. */
    err = m3sh_abort(&e, h1, m3sh_op(53u), controller, &info);
    m3sh_check(&r, "abort_a_restores_old",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_ABORTED &&
                   info.restored_binding_gen == 3u &&
                   e.hooks.restore_calls == 2 &&
                   e.hooks.restore_phase[1] ==
                       (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                   e.hooks.restore_abort_ctl_valid[1] == 1 &&
                   e.hooks.restore_len[1] == 8u &&
                   memcmp(e.hooks.restore_seen[1], "STATE-V1", 8u) == 0,
               "err=%s phase=%u restored=%llu restores=%d phase1=%u "
               "abortctl=%d",
               lvmps_err_name(err), info.phase,
               (unsigned long long)info.restored_binding_gen,
               e.hooks.restore_calls, e.hooks.restore_phase[1],
               e.hooks.restore_abort_ctl_valid[1]);
    memset(&cur, 0, sizeof(cur));
    err = e.slots->get_binding(e.slots->ctx, slot1, &cur, &e.diag);
    m3sh_check(&r, "aborted_serializable_binding",
               err == LV_OK && cur.binding_gen == 3u &&
                   m3sh_cell_eq(cur.provider, old1) &&
                   cur.handover_class ==
                       (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE,
               "err=%s gen=%llu class=%u", lvmps_err_name(err),
               (unsigned long long)cur.binding_gen, cur.handover_class);
    memset(&bout, 0, sizeof(bout));
    bout.buf = buf;
    bout.cap = sizeof(buf);
    memset(buf, 0, sizeof(buf));
    err = e.handover->export_baseline(e.handover->ctx, h1, &bout, &e.diag);
    m3sh_check(&r, "baseline_still_exportable_after_abort",
               err == LV_OK && bout.len == 8u &&
                   memcmp(buf, "STATE-V1", 8u) == 0,
               "err=%s len=%zu", lvmps_err_name(err), bout.len);

    /* ---- Slot 2: export failure retry + SERIALIZABLE -> REINIT_ONLY ---- */
    err = m3sh_create_slot(&e, "svc.ser.b", "m3.demo", &slot2);
    if (err == LV_OK) {
        err = m3sh_bind(&e, slot2, old2, (uint32_t)LV_PROVIDER_DIRECT,
                        (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE, 0u,
                        m3sh_op(2u), &b2);
    }
    m3sh_check(&r, "setup_b", err == LV_OK && b2.binding_gen == 1u, "err=%s",
               lvmps_err_name(err));
    memset(&p, 0, sizeof(p));
    m3sh_fill_prepare(&b2, &p, cand2, (uint32_t)LV_PROVIDER_DIRECT,
                      (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY,
                      m3sh_ctl(m3sh_op(60u), controller));
    p.compat.flags |= (uint32_t)LV_HANDOVER_COMPAT_STATE_LOSS_ACK;
    memset(&info, 0, sizeof(info));
    err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    h2 = info.handover_id;
    m3sh_check(&r, "prepare_b_reinit_with_ack",
               err == LV_OK && h2 != 0u && info.handover_class ==
                   (uint32_t)LV_PROTOCOL_HANDOVER_SERIALIZABLE,
               "err=%s id=%llu", lvmps_err_name(err),
               (unsigned long long)h2);
    e.hooks.export_ret = LV_E_ARENA_FULL;
    err = m3sh_drain(&e, h2, m3sh_op(61u), controller, &info);
    detail_ok = e.diag.detail != NULL &&
                strcmp(e.diag.detail, LVMPS_DETAIL_HANDOVER_BASELINE) == 0;
    m3sh_check(&r, "drain_export_failure_keeps_draining",
               err == LV_E_ARENA_FULL && detail_ok &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINING &&
                   info.baseline_len == 0u,
               "err=%s detail_ok=%d phase=%u", lvmps_err_name(err),
               detail_ok, info.phase);
    e.hooks.export_ret = LV_OK;
    err = m3sh_drain(&e, h2, m3sh_op(62u), controller, &info);
    m3sh_check(&r, "drain_retry_ok",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_DRAINED &&
                   info.baseline_len == 8u &&
                   info.baseline_digest == expect_digest,
               "err=%s phase=%u len=%llu", lvmps_err_name(err), info.phase,
               (unsigned long long)info.baseline_len);
    {
        int restores_before = e.hooks.restore_calls;
        err = m3sh_fence(&e, h2, m3sh_op(63u), controller, &info);
        m3sh_check(&r, "fence_reinit_no_restore",
                   err == LV_OK &&
                       info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED &&
                       info.compat.new_handover_class ==
                           (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY &&
                       info.new_binding_gen == 2u &&
                       e.hooks.restore_calls == restores_before,
                   "err=%s phase=%u newclass=%u restores=%d",
                   lvmps_err_name(err), info.phase,
                   info.compat.new_handover_class, e.hooks.restore_calls);
    }
    {
        lv_slot_binding fb;
        memset(&fb, 0, sizeof(fb));
        err = e.slots->get_binding(e.slots->ctx, slot2, &fb, &e.diag);
        m3sh_check(&r, "reinit_binding_class",
                   err == LV_OK && fb.binding_gen == 2u &&
                       fb.handover_class ==
                           (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY &&
                       m3sh_cell_eq(fb.provider, cand2),
                   "err=%s class=%u", lvmps_err_name(err),
                   fb.handover_class);
    }
    err = m3sh_commit(&e, h2, m3sh_op(64u), controller, &info);
    if (err == LV_OK) {
        err = m3sh_retire(&e, h2, m3sh_op(65u), controller, &info2);
    }
    m3sh_check(&r, "reinit_commit_retire",
               err == LV_OK &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED &&
                   info2.retire_pending == 0u,
               "err=%s phase=%u", lvmps_err_name(err), info2.phase);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_handover_serializable_test");
}

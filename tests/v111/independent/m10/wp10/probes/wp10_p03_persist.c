/* M10 WP-10 P03: durable store journal persistence/replay: crash between the
 * two confirmations (begin durable, confirm after restart), obligation state
 * survives restart, END survives restart, write failure / unknown outcome
 * never reports success and never commits the in-memory view.
 * Oracle: ownership.h persistence clause + D13 12.1/12.2 + C5. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/store.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static m10_ctx g;
const lv_store_ops *lvmps_store_ops_v1(void);
#define WP10_WRITER UINT64_C(0x5750313000000001)

static int getrec(wp10_env *e, lv_ownership *o, uint64_t obj, uint64_t gen, uint32_t dim,
                  lv_ownership_record *out, lv_diag *d)
{
    lv_ownership_key k = wp10_key(obj, gen, dim);
    memset(out, 0, sizeof(*out)); memset(d, 0, sizeof(*d));
    return (int)e->ops->get(o, &k, out, d);
}

static void persistence_roundtrip(wp10_env *e)
{
    char dir[] = "/var/tmp/wp10-store-XXXXXX";
    const lv_store_ops *sops = lvmps_store_ops_v1();
    lv_store *st = NULL; lv_ownership *own = NULL;
    lv_diag d; lv_err rc; lv_op_id op;
    lv_ownership_record r; lv_ownership_transfer tr; lv_ownership_obligation ob, oq; lv_ownership_stats stats;
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    uint64_t rec_id = 0u, tid = 0u, obid = 0u;
    if (mkdtemp(dir) == NULL) { m10_blocked(&g, "persist.mkdtemp", "mkdtemp failed"); return; }
    unsetenv("LVMPS_STORE_FAULT");
    memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir, &st, &d);
    m10_check(&g, "persist.store_open_at2", rc == LV_OK && st != NULL, "rc=%d", (int)rc);
    if (rc != LV_OK || st == NULL) return;
    memset(&d, 0, sizeof(d));
    rc = wp10_open_own(e, 64u, 64u, 32u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
    m10_check(&g, "persist.ownership_open_with_store", rc == LV_OK && own != NULL, "rc=%d detail=%s",
              (int)rc, d.detail ? d.detail : "NULL");
    if (rc != LV_OK || own == NULL) { (void)sops->close(st, &d); return; }
    wp10_op(e, &op);
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 7001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
      rc = e->ops->acquire(own, &ar, &r, &d); rec_id = r.record_id;
      m10_check(&g, "persist.acquire_durable", rc == LV_OK && rec_id != 0u, "rc=%d", (int)rc); }
    { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 7001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0xC1u);
      memset(&d, 0, sizeof(d)); memset(&ob, 0, sizeof(ob));
      rc = e->ops->obligation_add(own, &oa, &ob, &d); obid = ob.obligation_id;
      m10_check(&g, "persist.unknown_obligation_durable", rc == LV_OK && obid != 0u, "rc=%d", (int)rc); }
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 7001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c2); memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
      rc = e->ops->transfer_begin(own, &tq, &tr, &d); tid = tr.transfer_id;
      m10_check(&g, "persist.transfer_begin_durable", rc == LV_OK && tid != 0u &&
                tr.state == LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER && tr.open_obligations_at_begin == 1u,
                "rc=%d tid=%llu", (int)rc, (unsigned long long)tid); }
    /* ---- simulated crash between begin and confirm: close everything, reopen ---- */
    { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL;
      (void)sops->close(st, &cd); st = NULL; }
    memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir, &st, &d);
    m10_check(&g, "persist.store_reopen_after_crash", rc == LV_OK && st != NULL, "rc=%d", (int)rc);
    if (rc != LV_OK) return;
    memset(&d, 0, sizeof(d));
    rc = wp10_open_own(e, 64u, 64u, 32u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
    m10_check(&g, "persist.replay_open_ok", rc == LV_OK && own != NULL, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    if (rc != LV_OK) return;
    rc = getrec(e, own, 7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
    m10_check(&g, "persist.replayed_pending_state_before_confirm", rc == LV_OK && r.record_id == rec_id &&
              r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING && wp10_owner_eq(&r.owner, &c1) &&
              r.ownership_generation == 1u && r.pending_transfer_id == tid && r.unknown_effects == 1u &&
              r.obligations_open == 1u && r.obligations_handed_over == 0u, "rc=%d state=%u owner_c1=%d gen=%llu pending=%llu unknown=%llu open=%llu",
              (int)rc, r.state, wp10_owner_eq(&r.owner, &c1), (unsigned long long)r.ownership_generation,
              (unsigned long long)r.pending_transfer_id, (unsigned long long)r.unknown_effects, (unsigned long long)r.obligations_open);
    { memset(&tr, 0, sizeof(tr)); memset(&d, 0, sizeof(d)); rc = e->ops->get_transfer(own, tid, &tr, &d);
      m10_check(&g, "persist.replayed_transfer_pending_receiver", rc == LV_OK &&
                tr.state == LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER && tr.confirmations == 1u &&
                tr.required_confirmations == 2u && wp10_owner_eq(&tr.from, &c1) && wp10_owner_eq(&tr.to, &c2) &&
                tr.expected_ownership_generation == 1u && tr.new_ownership_generation == 0u,
                "rc=%d state=%u conf=%u", (int)rc, tr.state, tr.confirmations); }
    { lv_ownership_obligation oarr[4]; uint32_t cnt = 0u; lv_ownership_key k = wp10_key(7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE);
      memset(oarr, 0, sizeof(oarr)); memset(&d, 0, sizeof(d));
      rc = e->ops->list_obligations(own, &k, oarr, 4u, &cnt, &d);
      m10_check(&g, "persist.replayed_obligation_open_unknown", rc == LV_OK && cnt == 1u &&
                oarr[0].obligation_id == obid && oarr[0].kind == LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT &&
                oarr[0].state == LV_OWNERSHIP_OBLIGATION_OPEN && wp10_owner_eq(&oarr[0].responsible, &c1),
                "rc=%d cnt=%u state=%u", (int)rc, cnt, cnt ? oarr[0].state : 0u); }
    /* confirm after restart: obligations must still be handed over; gen advances */
    { lv_ownership_resolution rv = wp10_res(obid, LV_OWNERSHIP_RESOLUTION_HANDOVER, c2, "handover-after-restart");
      lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
      memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
      rc = e->ops->transfer_confirm(own, &cq, &tr, &r, &d);
      m10_check(&g, "persist.confirm_after_restart_effective", rc == LV_OK &&
                tr.state == LV_OWNERSHIP_TRANSFER_CONFIRMED && tr.new_ownership_generation == 2u &&
                wp10_owner_eq(&r.owner, &c2) && r.ownership_generation == 2u && r.unknown_effects == 1u,
                "rc=%d state=%u gen=%llu unknown=%llu", (int)rc, r.state,
                (unsigned long long)r.ownership_generation, (unsigned long long)r.unknown_effects); }
    { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL; (void)sops->close(st, &cd); st = NULL; }
    memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir, &st, &d); if (rc != LV_OK) { m10_check(&g, "persist.reopen2", 0, "rc=%d", (int)rc); return; }
    memset(&d, 0, sizeof(d));
    rc = wp10_open_own(e, 64u, 64u, 32u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
    if (rc != LV_OK) { m10_check(&g, "persist.reopen2_own", 0, "rc=%d", (int)rc); return; }
    rc = getrec(e, own, 7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
    m10_check(&g, "persist.replayed_confirmed_owner_receiver_gen2_unknown_kept", rc == LV_OK &&
              wp10_owner_eq(&r.owner, &c2) && r.ownership_generation == 2u && r.state == LV_OWNERSHIP_STATE_HELD &&
              r.unknown_effects == 1u && r.obligations_handed_over == 1u && r.obligations_open == 0u &&
              r.pending_transfer_id == 0u, "rc=%d owner_c2=%d gen=%llu unknown=%llu handed=%llu", (int)rc,
              wp10_owner_eq(&r.owner, &c2), (unsigned long long)r.ownership_generation,
              (unsigned long long)r.unknown_effects, (unsigned long long)r.obligations_handed_over);
    { lv_diag d2; memset(&d2, 0, sizeof(d2));
      lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, 1u);
      int rc_old = (int)e->ops->check_write(own, &wc, NULL, &d2);
      memset(&d2, 0, sizeof(d2));
      wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), 7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, 2u);
      int rc_new = (int)e->ops->check_write(own, &wc, NULL, &d2);
      m10_check(&g, "persist.replayed_write_rights_old_lost_new_holds", rc_old == LV_E_OWNER_MISMATCH && rc_new == LV_OK,
                "old=%d new=%d", rc_old, rc_new); }
    /* settle the handed-over unknown effect, release, and verify END + counters survive restart */
    { lv_ownership_resolution rv = wp10_res(obid, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, "external-evidence-after-restart");
      lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c2, wp10_hash_cell(e->c2), obid, rv);
      memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
      rc = e->ops->obligation_resolve(own, &orq, &oq, &d);
      m10_check(&g, "persist.settle_after_restart", rc == LV_OK && oq.state == LV_OWNERSHIP_OBLIGATION_SETTLED,
                "rc=%d state=%u", (int)rc, oq.state); }
    { lv_ownership_end_request er = wp10_end(op, e->c2, wp10_hash_cell(e->c2), 7001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 2u, c2);
      memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
      rc = e->ops->end(own, &er, &r, NULL, &d);
      m10_check(&g, "persist.end_release_durable", rc == LV_OK && r.state == LV_OWNERSHIP_STATE_ENDED &&
                r.ownership_generation == 3u && wp10_owner_eq(&r.owner, &c2), "rc=%d state=%u gen=%llu", (int)rc,
                r.state, (unsigned long long)r.ownership_generation); }
    { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL; (void)sops->close(st, &cd); st = NULL; }
    memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir, &st, &d); if (rc != LV_OK) { m10_check(&g, "persist.reopen3", 0, "rc=%d", (int)rc); return; }
    memset(&d, 0, sizeof(d));
    rc = wp10_open_own(e, 64u, 64u, 32u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
    if (rc != LV_OK) { m10_check(&g, "persist.reopen3_own", 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); return; }
    rc = getrec(e, own, 7001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
    m10_check(&g, "persist.replayed_ended_state_gen3_owner_c2_unknown0", rc == LV_OK &&
              r.state == LV_OWNERSHIP_STATE_ENDED && r.ownership_generation == 3u && wp10_owner_eq(&r.owner, &c2) &&
              (r.flags & LV_OWNERSHIP_FLAG_ENDED) != 0u && r.unknown_effects == 0u &&
              r.obligations_settled == 1u && r.obligations_handed_over == 0u, "rc=%d state=%u gen=%llu unknown=%llu settled=%llu flags=0x%x",
              (int)rc, r.state, (unsigned long long)r.ownership_generation, (unsigned long long)r.unknown_effects,
              (unsigned long long)r.obligations_settled, r.flags);
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), 7001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 3u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(own, &wc, NULL, &d);
      m10_check(&g, "persist.replayed_ended_write_refused", rc == LV_E_OWNER_MISMATCH && d.detail &&
                strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
    /* ids after replay keep increasing: never reused */
    { lv_ownership_record nr;
      lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 7002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d)); memset(&nr, 0, sizeof(nr));
      rc = e->ops->acquire(own, &ar, &nr, &d);
      m10_check(&g, "persist.record_id_monotonic_after_replay", rc == LV_OK && nr.record_id > rec_id, "rc=%d new=%llu old=%llu",
                (int)rc, (unsigned long long)nr.record_id, (unsigned long long)rec_id); }
    { lv_ownership_obligation nob;
      lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 7002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_OTHER, 1u); memset(&d, 0, sizeof(d)); memset(&nob, 0, sizeof(nob));
      rc = e->ops->obligation_add(own, &oa, &nob, &d);
      m10_check(&g, "persist.obligation_id_monotonic_after_replay", rc == LV_OK && nob.obligation_id > obid, "rc=%d new=%llu old=%llu",
                (int)rc, (unsigned long long)nob.obligation_id, (unsigned long long)obid); }
    { lv_ownership_transfer ntr;
      lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 7002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c2); memset(&d, 0, sizeof(d)); memset(&ntr, 0, sizeof(ntr));
      rc = e->ops->transfer_begin(own, &tq, &ntr, &d);
      m10_check(&g, "persist.transfer_id_monotonic_after_replay", rc == LV_OK && ntr.transfer_id > tid, "rc=%d new=%llu old=%llu",
                (int)rc, (unsigned long long)ntr.transfer_id, (unsigned long long)tid); }
    { memset(&stats, 0, sizeof(stats)); stats.struct_size = (uint32_t)sizeof(stats); memset(&d, 0, sizeof(d));
      rc = e->ops->stats(own, &stats, &d);
      m10_check(&g, "persist.replayed_stats_consistent", rc == LV_OK && stats.objects == 2u && stats.held == 0u &&
                stats.transfer_pending == 1u && stats.ended == 1u && stats.unknown_effects == 0u &&
                stats.transfers_started == 2u && stats.transfers_confirmed == 1u,
                "objects=%llu held=%llu pending=%llu ended=%llu unknown=%llu started=%llu confirmed=%llu",
                (unsigned long long)stats.objects, (unsigned long long)stats.held, (unsigned long long)stats.transfer_pending,
                (unsigned long long)stats.ended, (unsigned long long)stats.unknown_effects, (unsigned long long)stats.transfers_started,
                (unsigned long long)stats.transfers_confirmed); }
    { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); (void)sops->close(st, &cd); }
}

static void store_fail_closed(wp10_env *e)
{
    char dir[] = "/var/tmp/wp10-fault-XXXXXX";
    const lv_store_ops *sops = lvmps_store_ops_v1();
    lv_store *st = NULL; lv_ownership *own = NULL; lv_diag d; lv_err rc; lv_op_id op;
    lv_ownership_record r; lv_ownership_owner c1 = wp10_owner_cell(e->c1); lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    uint64_t recid = 0u;
    if (mkdtemp(dir) == NULL) { m10_blocked(&g, "fault.mkdtemp", "mkdtemp failed"); return; }
    /* no store with durable requirement -> fail closed */
    memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT2_MULTI_FILE, 0u, NULL, &own, &d);
    m10_check(&g, "fault.no_store_at2_rejected", rc == LV_E_NOT_READY && own == NULL &&
              wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_STORE), "rc=%d detail=%s",
              (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT1_ATOMIC_REPLACE, 0u, NULL, &own, &d);
    m10_check(&g, "fault.no_store_at1_rejected", rc == LV_E_NOT_READY && own == NULL && d.detail &&
              strcmp(d.detail, "ownership.store") == 0, "rc=%d", (int)rc);
    unsetenv("LVMPS_STORE_FAULT"); memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir, &st, &d);
    if (rc != LV_OK || st == NULL) { m10_check(&g, "fault.store_open", 0, "rc=%d", (int)rc); return; }
    /* missing writer id, unsupported AT3 -> fail closed */
    memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, 0u, NULL, &own, &d);
    m10_check(&g, "fault.zero_writer_id_rejected", rc == LV_E_NOT_READY && own == NULL && d.detail &&
              strcmp(d.detail, "ownership.store") == 0, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT3_REPO_COMMIT, WP10_WRITER, NULL, &own, &d);
    m10_check(&g, "fault.at3_unsupported_fail_closed", rc == LV_E_NOT_READY && own == NULL && d.detail &&
              strcmp(d.detail, "ownership.store") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)sops->close(st, &cd); st = NULL; }
    /* write_fail: append fails before any bytes -> no success, memory unchanged, absent after restart */
    { char dir2[] = "/var/tmp/wp10-wfail-XXXXXX";
      if (mkdtemp(dir2) == NULL) { m10_blocked(&g, "fault.mkdtemp2", "mkdtemp failed"); return; }
      setenv("LVMPS_STORE_FAULT", "write_fail", 1); memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir2, &st, &d);
      unsetenv("LVMPS_STORE_FAULT");
      if (rc != LV_OK || st == NULL) { m10_check(&g, "fault.write_fail_store_open", 0, "rc=%d", (int)rc); return; }
      memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
      if (rc != LV_OK) { m10_check(&g, "fault.write_fail_own_open", 0, "rc=%d", (int)rc); return; }
      wp10_op(e, &op);
      { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 7101u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
        rc = e->ops->acquire(own, &ar, &r, &d);
        m10_check(&g, "fault.write_fail_acquire_fails_named_store", rc == LV_E_NOT_READY && r.record_id == 0u &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_STORE),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
      { lv_diag gd; int grc = getrec(e, own, 7101u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &gd);
        lv_ownership_stats stt; memset(&stt, 0, sizeof(stt)); stt.struct_size = (uint32_t)sizeof(stt);
        lv_diag sd; memset(&sd, 0, sizeof(sd)); (void)e->ops->stats(own, &stt, &sd);
        m10_check(&g, "fault.write_fail_memory_not_committed", grc == LV_E_STALE_HANDLE && stt.objects == 0u && stt.held == 0u,
                  "get=%d objects=%llu", grc, (unsigned long long)stt.objects); }
      { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL; (void)sops->close(st, &cd); st = NULL; }
      memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir2, &st, &d);
      memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
      if (rc == LV_OK) {
          lv_diag gd; int grc = getrec(e, own, 7101u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &gd);
          m10_check(&g, "fault.write_fail_not_replayed_after_restart", grc == LV_E_STALE_HANDLE, "get=%d", grc);
          { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL; (void)sops->close(st, &cd); st = NULL; }
      } else { m10_check(&g, "fault.write_fail_reopen_own", 0, "rc=%d", (int)rc); }
    }
    /* fsync_file_fail: outcome unsynced/unknown -> no success, memory unchanged; restart must be all-or-nothing */
    { char dir3[] = "/var/tmp/wp10-ufail-XXXXXX"; int visible = 0, absent = 0;
      if (mkdtemp(dir3) == NULL) { m10_blocked(&g, "fault.mkdtemp3", "mkdtemp failed"); return; }
      setenv("LVMPS_STORE_FAULT", "fsync_file_fail", 1); memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir3, &st, &d);
      unsetenv("LVMPS_STORE_FAULT");
      if (rc != LV_OK || st == NULL) { m10_check(&g, "fault.fsync_store_open", 0, "rc=%d", (int)rc); return; }
      memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
      if (rc != LV_OK) { m10_check(&g, "fault.fsync_own_open", 0, "rc=%d", (int)rc); return; }
      { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 7201u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp); memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
        rc = e->ops->acquire(own, &ar, &r, &d);
        m10_check(&g, "fault.unsynced_acquire_not_reported_success", rc == LV_E_NOT_READY && r.record_id == 0u &&
                  d.detail != NULL && strcmp(d.detail, "ownership.store") == 0, "rc=%d status=%d reason=%d detail=%s",
                  (int)rc, (int)d.status, (int)d.reason, d.detail ? d.detail : "NULL"); }
      { lv_diag gd; int grc = getrec(e, own, 7201u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &gd);
        m10_check(&g, "fault.unsynced_memory_not_committed", grc == LV_E_STALE_HANDLE, "get=%d", grc); }
      recid = 0u;
      { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); own = NULL; (void)sops->close(st, &cd); st = NULL; }
      memset(&d, 0, sizeof(d)); rc = wp10_open_store(dir3, &st, &d);
      memset(&d, 0, sizeof(d)); rc = wp10_open_own(e, 8u, 8u, 8u, sops, st, (uint32_t)LV_AT2_MULTI_FILE, WP10_WRITER, NULL, &own, &d);
      if (rc == LV_OK) {
          lv_diag gd; int grc = getrec(e, own, 7201u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &gd);
          if (grc == LV_E_STALE_HANDLE) absent = 1;
          if (grc == LV_OK && r.state == LV_OWNERSHIP_STATE_HELD && wp10_owner_eq(&r.owner, &c1) &&
              r.ownership_generation == 1u && r.record_id != 0u) visible = 1;
          m10_check(&g, "fault.unsynced_restart_all_or_nothing", absent || visible,
                    "get=%d visible=%d absent=%d state=%u", grc, visible, absent, grc == LV_OK ? r.state : 0u);
          { lv_diag cd; memset(&cd, 0, sizeof(cd)); (void)e->ops->close(own, &cd); (void)sops->close(st, &cd); }
      } else { m10_check(&g, "fault.unsynced_reopen_own", 0, "rc=%d", (int)rc); }
    }
    (void)recid;
}

int main(void)
{
    wp10_env e; lv_err err;
    m10_init(&g, "M10-WP10-P03", "real-abi");
    err = wp10_env_start(&e, 0);
    if (err != LV_OK) { m10_blocked(&g, "environment.start", "wp10_env_start rc=%d", (int)err); return m10_finish(&g); }
    persistence_roundtrip(&e);
    store_fail_closed(&e);
    wp10_env_stop(&e);
    return m10_finish(&g);
}

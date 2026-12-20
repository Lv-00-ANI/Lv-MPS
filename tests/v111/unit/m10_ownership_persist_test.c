/* M10 WP-10 ownership persistence / crash-before-confirm unit test.
 *
 * Uses the real M6b store ops (journal append at AT2) in a private /var/tmp
 * root: durable acquire, obligation add, transfer begin; close (crash) and
 * reopen replays the writer stream so the pending two-party transfer, its
 * obligations and the old owner are intact; confirm after recovery moves the
 * owner atomically; END RELEASE survives restart. A delegating store fault
 * injector proves durable-write failure/unknown/unsynced returns
 * LV_E_NOT_READY (ownership.store) and leaves the in-memory view unchanged.
 */
#include "unit/m10_ownership_test_util.h"

#include <sys/stat.h>
#include <unistd.h>

extern const lv_store_ops *lvmps_store_ops_v1(void);

typedef struct m10o_flaky {
    const lv_store_ops *real;
    lv_store *real_handle;
    int mode; /* 0 pass, 1 error, 2 durable but UNKNOWN, 3 unsynced */
    int appends;
} m10o_flaky;

static lv_err m10o_flaky_append(lv_store *store,
                                const lv_store_log_append *spec,
                                lv_store_log_append_result *out,
                                lv_diag *diag)
{
    m10o_flaky *f = (m10o_flaky *)(void *)store;
    lv_err err;
    f->appends++;
    if (f->mode == 1) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        return LV_E_NOT_READY;
    }
    if (f->mode == 3) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->outcome = (uint32_t)LV_STORE_OUTCOME_PUBLISHED_UNSYNCED;
        out->achieved_durability = 0u;
        out->persisted = 0u;
        out->sequence = 1u;
        return LV_OK;
    }
    err = f->real->append_log(f->real_handle, spec, out, diag);
    if (err != LV_OK) {
        return err;
    }
    if (f->mode == 2) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_UNKNOWN;
        out->persisted = 0u;
    }
    return LV_OK;
}

static lv_err m10o_flaky_scan(lv_store *store,
                              const lv_store_log_scan *spec,
                              lv_store_log_scan_result *out, lv_diag *diag)
{
    m10o_flaky *f = (m10o_flaky *)(void *)store;
    return f->real->scan_log(f->real_handle, spec, out, diag);
}

static lv_ownership_acquire_request p_acq(m10o_env *e,
                                          lv_ownership_owner owner,
                                          lv_cell_id actor, uint64_t ahash,
                                          uint64_t oid, uint64_t ogen,
                                          uint32_t dim)
{
    lv_ownership_acquire_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    (void)m10o_op(e, &req.op);
    req.actor = actor;
    req.actor_id_hash = ahash;
    req.object_id = oid;
    req.object_generation = ogen;
    req.dimension = dim;
    req.owner = owner;
    return req;
}

int main(void)
{
    m10o_result r;
    m10o_env e;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id c1;
    lv_cell_id c2;
    lv_ownership_owner o1;
    lv_ownership_owner o2;
    uint64_t h1;
    uint64_t h2;
    const lv_store_ops *sops;
    lv_store *store = NULL;
    lv_store_open_config ocfg;
    char root_dir[256];
    char cleanup[320];
    lv_ownership_record rec;
    lv_ownership_record rec2;
    lv_ownership_record rec3;
    lv_ownership_transfer tr;
    lv_ownership_transfer tr2;
    lv_ownership_obligation ob;
    lv_ownership_obligation ob2;
    lv_ownership_key key;
    lv_ownership_obligation_add_request oadd;
    lv_ownership_transfer_request treq;
    lv_ownership_transfer_confirm_request creq;
    lv_ownership_resolution res[1];
    lv_ownership_obligation_resolve_request rreq;
    lv_ownership_end_request ereq;
    lv_ownership_write_check cw;
    lv_ownership_stats st;
    uint32_t n = 0u;
    uint8_t *payload = NULL;
    lv_log_record lrecs[8];
    lv_store_log_scan scan;
    lv_store_log_scan_result sres;
    lv_diag sdiag;
    lv_ownership *fsvc = NULL;
    m10o_flaky flaky;
    lv_store_ops fake_ops;
    lv_ownership_config fcfg;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    err = m10o_start(&e, 1);
    if (err == LV_OK) {
        err = m10o_add_cell(&e, zero, &root);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c1);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c2);
    }
    m10o_check(&r, "real_cells_and_env", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_persist_test");
    }
    o1 = m10o_owner_cell(c1);
    o2 = m10o_owner_cell(c2);
    h1 = m10o_hash_cell(c1);
    h2 = m10o_hash_cell(c2);

    sops = lvmps_store_ops_v1();
    (void)snprintf(root_dir, sizeof(root_dir), "/var/tmp/lvmps-m10o-%ld",
                   (long)getpid());
    m10o_check(&r, "real_store_ops_present", sops != NULL &&
                   sops->api_version == LVMPS_STORE_API_VERSION,
               "ops=%p", (void *)sops);
    (void)mkdir(root_dir, 0700);
    memset(&ocfg, 0, sizeof(ocfg));
    ocfg.struct_size = (uint32_t)sizeof(ocfg);
    ocfg.root_path = root_dir;
    ocfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    err = sops->open(&ocfg, &store, &e.diag);
    m10o_check(&r, "open_real_m6b_store_at2", err == LV_OK && store != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_persist_test");
    }
    err = m10o_open_ex(&e, 32u, 64u, 32u, sops, store,
                       (uint32_t)LV_AT2_MULTI_FILE, UINT64_C(0x4d31304f), NULL);
    m10o_check(&r, "open_ownership_with_real_store", err == LV_OK &&
                   e.own != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        (void)sops->close(store, &e.diag);
        return m10o_finish(&r, "m10_ownership_persist_test");
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 900u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;

    {
        lv_ownership_acquire_request areq = p_acq(
            &e, o1, c1, h1, 900u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE);
        err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    }
    memset(&oadd, 0, sizeof(oadd));
    oadd.struct_size = (uint32_t)sizeof(oadd);
    (void)m10o_op(&e, &oadd.op);
    oadd.actor = c1;
    oadd.actor_id_hash = h1;
    oadd.object_id = 900u;
    oadd.object_generation = 1u;
    oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT;
    oadd.ref = 9001u;
    oadd.evidence = m10o_ev("unknown-effect-before-crash");
    err = err == LV_OK ? e.ops->obligation_add(e.own, &oadd, &ob, &e.diag)
                       : err;
    m10o_check(&r, "durable_acquire_and_unknown_obligation",
               err == LV_OK && ob.obligation_id != 0u,
               "err=%s", lvmps_err_name(err));
    memset(&treq, 0, sizeof(treq));
    treq.struct_size = (uint32_t)sizeof(treq);
    (void)m10o_op(&e, &treq.op);
    treq.actor = c1;
    treq.actor_id_hash = h1;
    treq.object_id = 900u;
    treq.object_generation = 1u;
    treq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    treq.expected_ownership_generation = 1u;
    treq.receiver = o2;
    treq.evidence = m10o_ev("begin-before-crash");
    err = err == LV_OK ? e.ops->transfer_begin(e.own, &treq, &tr, &e.diag)
                       : err;
    m10o_check(&r, "durable_transfer_begin", err == LV_OK &&
                   tr.transfer_id != 0u &&
                   tr.open_obligations_at_begin == 1u,
               "err=%s tid=%llu", lvmps_err_name(err),
               (unsigned long long)tr.transfer_id);
    (void)e.ops->close(e.own, &e.diag);
    e.own = NULL; /* crash after begin, before confirm */

    /* confirm durable journal records exist in the real store stream */
    memset(lrecs, 0, sizeof(lrecs));
    memset(&scan, 0, sizeof(scan));
    memset(&sres, 0, sizeof(sres));
    memset(&sdiag, 0, sizeof(sdiag));
    payload = (uint8_t *)malloc(65536u);
    scan.struct_size = (uint32_t)sizeof(scan);
    scan.writer_id = UINT64_C(0x4d31304f);
    scan.out_records = lrecs;
    scan.record_cap = 8u;
    scan.payload_buf = payload;
    scan.payload_cap = 65536u;
    sres.struct_size = (uint32_t)sizeof(sres);
    err = payload != NULL
              ? sops->scan_log(store, &scan, &sres, &sdiag)
              : LV_E_ARENA_FULL;
    m10o_check(&r, "real_store_journal_has_durable_events",
               err == LV_OK && sres.records_read == 3u &&
                   lrecs[0].writer_id == UINT64_C(0x4d31304f),
               "err=%s records=%u", lvmps_err_name(err), sres.records_read);
    free(payload);

    err = m10o_open_ex(&e, 32u, 64u, 32u, sops, store,
                       (uint32_t)LV_AT2_MULTI_FILE, UINT64_C(0x4d31304f), NULL);
    m10o_check(&r, "reopen_replays_journal", err == LV_OK && e.own != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        (void)sops->close(store, &e.diag);
        return m10o_finish(&r, "m10_ownership_persist_test");
    }
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "recovered_pending_transfer_keeps_old_owner",
               err == LV_OK &&
                   rec.state ==
                       (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
                   rec.owner.cell.instance == c1.instance &&
                   rec.ownership_generation == 1u &&
                   rec.pending_transfer_id == tr.transfer_id &&
                   rec.obligations_open == 1u && rec.unknown_effects == 1u,
               "err=%s state=%u owner=%llu gen=%llu pending=%llu open=%llu",
               lvmps_err_name(err), rec.state,
               (unsigned long long)rec.owner.cell.instance,
               (unsigned long long)rec.ownership_generation,
               (unsigned long long)rec.pending_transfer_id,
               (unsigned long long)rec.obligations_open);
    err = e.ops->get_transfer(e.own, tr.transfer_id, &tr2, &e.diag);
    m10o_check(&r, "recovered_transfer_is_pending_receiver",
               err == LV_OK &&
                   tr2.state ==
                       (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER &&
                   tr2.confirmations == 1u &&
                   tr2.open_obligations_at_begin == 1u,
               "err=%s state=%u conf=%u", lvmps_err_name(err), tr2.state,
               tr2.confirmations);
    err = e.ops->list_obligations(e.own, &key, &ob2, 4u, &n, &e.diag);
    m10o_check(&r, "recovered_unknown_obligation_open",
               err == LV_OK && n == 1u &&
                   ob2.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN &&
                   ob2.obligation_id == ob.obligation_id &&
                   ob2.kind ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT,
               "err=%s n=%u state=%u", lvmps_err_name(err), n, ob2.state);
    cw = (lv_ownership_write_check){0};
    cw.struct_size = (uint32_t)sizeof(cw);
    (void)m10o_op(&e, &cw.op);
    cw.actor = c1;
    cw.actor_id_hash = h1;
    cw.object_id = 900u;
    cw.object_generation = 1u;
    cw.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    cw.ownership_generation = 1u;
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "recovered_old_owner_still_writable_while_pending",
               err == LV_OK, "err=%s", lvmps_err_name(err));

    /* confirm after recovery: every open obligation resolved atomically */
    memset(&creq, 0, sizeof(creq));
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 1u;
    memset(res, 0, sizeof(res));
    res[0].struct_size = (uint32_t)sizeof(res[0]);
    res[0].obligation_id = ob.obligation_id;
    res[0].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER;
    res[0].new_responsible = o2;
    res[0].evidence = m10o_ev("receiver-takes-responsibility");
    creq.resolution_count = 1u;
    creq.resolutions = res;
    err = e.ops->transfer_confirm(e.own, &creq, &tr2, &rec2, &e.diag);
    m10o_check(&r, "confirm_after_crash_recovery_succeeds",
               err == LV_OK &&
                   rec2.owner.cell.instance == c2.instance &&
                   rec2.ownership_generation == 2u &&
                   rec2.unknown_effects == 1u &&
                   tr2.state == (uint32_t)LV_OWNERSHIP_TRANSFER_CONFIRMED,
               "err=%s detail=%s gen=%llu", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?",
               (unsigned long long)rec2.ownership_generation);
    (void)e.ops->close(e.own, &e.diag);
    e.own = NULL;

    /* second restart: confirmed state and handed-over unknown survive */
    err = m10o_open_ex(&e, 32u, 64u, 32u, sops, store,
                       (uint32_t)LV_AT2_MULTI_FILE, UINT64_C(0x4d31304f), NULL);
    if (err == LV_OK) {
        err = e.ops->get(e.own, &key, &rec, &e.diag);
    }
    m10o_check(&r, "confirmed_owner_and_unknown_survive_second_restart",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.owner.cell.instance == c2.instance &&
                   rec.ownership_generation == 2u &&
                   rec.unknown_effects == 1u &&
                   rec.obligations_handed_over == 1u,
               "err=%s state=%u owner=%llu gen=%llu unknown=%llu",
               lvmps_err_name(err), rec.state,
               (unsigned long long)rec.owner.cell.instance,
               (unsigned long long)rec.ownership_generation,
               (unsigned long long)rec.unknown_effects);
    err = e.ops->list_obligations(e.own, &key, &ob2, 4u, &n, &e.diag);
    m10o_check(&r, "handed_over_unknown_responsible_is_receiver_after_restart",
               err == LV_OK && n == 1u &&
                   ob2.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                   ob2.responsible.cell.instance == c2.instance &&
                   ob2.kind ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT,
               "err=%s n=%u state=%u", lvmps_err_name(err), n, ob2.state);
    if (err == LV_OK) {
        (void)e.ops->list(e.own, (const lv_ownership_filter *)NULL, NULL, 0u,
                          &n, &e.diag);
    }
    {
        lv_ownership_filter flt;
        memset(&flt, 0, sizeof(flt));
        flt.struct_size = (uint32_t)sizeof(flt);
        err = e.ops->list(e.own, &flt, &rec3, 8u, &n, &e.diag);
        m10o_check(&r, "recovered_records_listed", err == LV_OK && n == 1u &&
                       rec3.owner.cell.instance == c2.instance,
                   "err=%s n=%u", lvmps_err_name(err), n);
    }
    /* new ids continue monotonic after recovery */
    {
        lv_ownership_acquire_request areq =
            p_acq(&e, o1, c1, h1, 901u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE);
        err = e.ops->acquire(e.own, &areq, &rec3, &e.diag);
        m10o_check(&r, "post_recovery_record_id_monotonic",
                   err == LV_OK && rec3.record_id > rec.record_id,
                   "err=%s id=%llu", lvmps_err_name(err),
                   (unsigned long long)rec3.record_id);
        memset(&oadd, 0, sizeof(oadd));
        oadd.struct_size = (uint32_t)sizeof(oadd);
        (void)m10o_op(&e, &oadd.op);
        oadd.actor = c1;
        oadd.actor_id_hash = h1;
        oadd.object_id = 901u;
        oadd.object_generation = 1u;
        oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER;
        err = e.ops->obligation_add(e.own, &oadd, &ob2, &e.diag);
        m10o_check(&r, "post_recovery_obligation_id_monotonic",
                   err == LV_OK && ob2.obligation_id > ob.obligation_id,
                   "err=%s id=%llu", lvmps_err_name(err),
                   (unsigned long long)ob2.obligation_id);
        memset(&rreq, 0, sizeof(rreq));
        rreq.struct_size = (uint32_t)sizeof(rreq);
        (void)m10o_op(&e, &rreq.op);
        rreq.actor = c1;
        rreq.actor_id_hash = h1;
        rreq.obligation_id = ob2.obligation_id;
        rreq.resolution.struct_size = (uint32_t)sizeof(rreq.resolution);
        rreq.resolution.obligation_id = ob2.obligation_id;
        rreq.resolution.resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
        rreq.resolution.evidence = m10o_ev("settled-before-release");
        err = e.ops->obligation_resolve(e.own, &rreq, NULL, &e.diag);
        memset(&ereq, 0, sizeof(ereq));
        ereq.struct_size = (uint32_t)sizeof(ereq);
        (void)m10o_op(&e, &ereq.op);
        ereq.actor = c1;
        ereq.actor_id_hash = h1;
        ereq.object_id = 901u;
        ereq.object_generation = 1u;
        ereq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        ereq.action = (uint32_t)LV_OWNERSHIP_END_RELEASE;
        ereq.expected_ownership_generation = 1u;
        err = e.ops->end(e.own, &ereq, &rec3, NULL, &e.diag);
        m10o_check(&r, "durable_end_release", err == LV_OK &&
                       rec3.state == (uint32_t)LV_OWNERSHIP_STATE_ENDED &&
                       rec3.ownership_generation == 2u,
                   "err=%s state=%u", lvmps_err_name(err), rec3.state);
    }
    (void)e.ops->close(e.own, &e.diag);
    e.own = NULL;
    err = m10o_open_ex(&e, 32u, 64u, 32u, sops, store,
                       (uint32_t)LV_AT2_MULTI_FILE, UINT64_C(0x4d31304f), NULL);
    if (err == LV_OK) {
        lv_ownership_key k2 = key;
        k2.object_id = 901u;
        err = e.ops->get(e.own, &k2, &rec3, &e.diag);
    }
    m10o_check(&r, "ended_record_survives_restart",
               err == LV_OK &&
                   rec3.state == (uint32_t)LV_OWNERSHIP_STATE_ENDED &&
                   rec3.ownership_generation == 2u,
               "err=%s state=%u", lvmps_err_name(err), rec3.state);
    if (e.own != NULL) {
        (void)e.ops->close(e.own, &e.diag);
        e.own = NULL;
    }

    /* ---- store fault injection: failure leaves memory uncommitted ---- */
    memset(&flaky, 0, sizeof(flaky));
    flaky.real = sops;
    flaky.real_handle = store;
    memset(&fake_ops, 0, sizeof(fake_ops));
    fake_ops.api_version = LVMPS_STORE_API_VERSION;
    fake_ops.struct_size = (uint32_t)sizeof(fake_ops);
    fake_ops.ctx = &flaky;
    fake_ops.append_log = m10o_flaky_append;
    fake_ops.scan_log = m10o_flaky_scan;
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.struct_size = (uint32_t)sizeof(fcfg);
    fcfg.arena = e.base.arena;
    fcfg.cells = e.base.cells;
    fcfg.gate = e.base.gate;
    fcfg.faults = e.base.faults;
    fcfg.types = e.base.ts;
    fcfg.store = &fake_ops;
    fcfg.store_handle = (lv_store *)(void *)&flaky;
    fcfg.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    fcfg.max_objects = 16u;
    fcfg.max_obligations = 16u;
    fcfg.max_transfers = 16u;
    fcfg.writer_id = UINT64_C(0x4d313046);
    fcfg.clock = m10o_clock;
    err = e.ops->open(e.ops->ctx, &fcfg, &fsvc, &e.diag);
    m10o_check(&r, "open_flaky_store_service", err == LV_OK && fsvc != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err == LV_OK) {
        lv_ownership_acquire_request areq =
            p_acq(&e, o1, c1, h1, 950u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE);
        lv_ownership_key k950;
        memset(&k950, 0, sizeof(k950));
        k950.struct_size = (uint32_t)sizeof(k950);
        k950.object_id = 950u;
        k950.object_generation = 1u;
        k950.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        flaky.mode = 1;
        err = e.ops->acquire(fsvc, &areq, NULL, &e.diag);
        m10o_check(&r, "failed_durable_write_returns_store_not_ready",
                   err == LV_E_NOT_READY &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_STORE),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        err = e.ops->get(fsvc, &k950, &rec, &e.diag);
        m10o_check(&r, "failed_durable_acquire_not_visible_in_memory",
                   err == LV_E_STALE_HANDLE &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_UNKNOWN),
                   "err=%s", lvmps_err_name(err));
        flaky.mode = 0;
        err = e.ops->acquire(fsvc, &areq, &rec, &e.diag);
        m10o_check(&r, "retry_acquire_with_working_store_ok",
                   err == LV_OK && rec.record_id != 0u,
                   "err=%s", lvmps_err_name(err));
        /* unsynced append on transfer begin: record must remain HELD */
        memset(&treq, 0, sizeof(treq));
        treq.struct_size = (uint32_t)sizeof(treq);
        (void)m10o_op(&e, &treq.op);
        treq.actor = c1;
        treq.actor_id_hash = h1;
        treq.object_id = 950u;
        treq.object_generation = 1u;
        treq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        treq.expected_ownership_generation = 1u;
        treq.receiver = o2;
        treq.evidence = m10o_ev("begin-flaky");
        flaky.mode = 3;
        err = e.ops->transfer_begin(fsvc, &treq, NULL, &e.diag);
        m10o_check(&r, "unsynced_append_rejected_store_not_ready",
                   err == LV_E_NOT_READY &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_STORE),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        err = e.ops->get(fsvc, &k950, &rec2, &e.diag);
        m10o_check(&r, "unsynced_transfer_begin_not_committed_in_memory",
                   err == LV_OK &&
                       rec2.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                       rec2.owner.cell.instance == c1.instance &&
                       rec2.pending_transfer_id == 0u &&
                       rec2.ownership_generation == 1u,
                   "err=%s state=%u pending=%llu", lvmps_err_name(err),
                   rec2.state,
                   (unsigned long long)rec2.pending_transfer_id);
        {
            lv_ownership_transfer_filter tf;
            memset(&tf, 0, sizeof(tf));
            tf.struct_size = (uint32_t)sizeof(tf);
            tf.object_id = 950u;
            err = e.ops->list_transfers(fsvc, &tf, NULL, 0u, &n, &e.diag);
            m10o_check(&r, "unsynced_transfer_begin_left_no_transfer",
                       err == LV_OK && n == 0u, "err=%s n=%u",
                       lvmps_err_name(err), n);
        }
        flaky.mode = 0;
        err = e.ops->transfer_begin(fsvc, &treq, &tr, &e.diag);
        memset(&creq, 0, sizeof(creq));
        creq.struct_size = (uint32_t)sizeof(creq);
        (void)m10o_op(&e, &creq.op);
        creq.actor = c2;
        creq.actor_id_hash = h2;
        creq.transfer_id = tr.transfer_id;
        creq.expected_ownership_generation = 1u;
        creq.accept = 1u;
        err = err == LV_OK ? e.ops->transfer_confirm(fsvc, &creq, NULL, &rec, &e.diag)
                           : err;
        m10o_check(&r, "flaky_transfer_confirm_ok_with_store_working",
                   err == LV_OK && rec.owner.cell.instance == c2.instance &&
                       rec.ownership_generation == 2u,
                   "err=%s", lvmps_err_name(err));
        memset(&oadd, 0, sizeof(oadd));
        oadd.struct_size = (uint32_t)sizeof(oadd);
        (void)m10o_op(&e, &oadd.op);
        oadd.actor = c2;
        oadd.actor_id_hash = h2;
        oadd.object_id = 950u;
        oadd.object_generation = 1u;
        oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER;
        flaky.mode = 2; /* durable write lands but caller gets UNKNOWN */
        err = e.ops->obligation_add(fsvc, &oadd, NULL, &e.diag);
        m10o_check(&r, "unknown_append_outcome_not_reported_success",
                   err == LV_E_NOT_READY &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_STORE),
                   "err=%s detail=%s reason=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?",
                   lvmps_reason_name(e.diag.reason));
        err = e.ops->list_obligations(fsvc, &k950, &ob, 4u, &n, &e.diag);
        m10o_check(&r, "unknown_append_outcome_not_visible_in_memory",
                   err == LV_OK && n == 0u, "err=%s n=%u",
                   lvmps_err_name(err), n);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = e.ops->stats(fsvc, &st, &e.diag);
        m10o_check(&r, "store_failures_counted_as_rejects",
                   err == LV_OK && st.rejects >= 4u,
                   "err=%s rejects=%llu", lvmps_err_name(err),
                   (unsigned long long)st.rejects);
        (void)e.ops->close(fsvc, &e.diag);
    }

    /* store-config validation */
    err = m10o_open_ex(&e, 8u, 8u, 8u, sops, store,
                       (uint32_t)LV_AT2_MULTI_FILE, 0u, NULL);
    m10o_check(&r, "store_without_writer_id_rejected",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STORE) &&
                   e.own == NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = m10o_open_ex(&e, 8u, 8u, 8u, sops, store,
                       (uint32_t)LV_AT3_REPO_COMMIT, UINT64_C(0x4d313047),
                       NULL);
    m10o_check(&r, "journal_unsupported_durability_level_fails_closed",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STORE) &&
                   e.own == NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    (void)sops->close(store, &e.diag);
    (void)snprintf(cleanup, sizeof(cleanup), "rm -rf %s", root_dir);
    { int clean_rc = system(cleanup); (void)clean_rc; }
    m10o_stop(&e);
    return m10o_finish(&r, "m10_ownership_persist_test");
}

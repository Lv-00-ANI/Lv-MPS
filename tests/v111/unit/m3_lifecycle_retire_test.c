/* M3.C retire / tombstone unit test (MPS-45): real type system + base roots
 * + CIC decider, real retire guard, real kplug.type_system retire extension.
 * Covers live-reference rejection, current/base refusal, tombstone
 * idempotency, multi-version coexistence, no resurrection on re-register /
 * pin / view compile / snapshot import, and checker binding retirement.
 */
#include "unit/m2_type_test_util.h"

#include "internal/lifecycle/lifecycle_internal.h"
#include "internal/type/type_internal.h"

#include <lvmps/kernel/retire.h>

static void fill_type_pin(lv_type_pin *pin, uint64_t type_id, uint64_t ver,
                          uint64_t content_hash)
{
    memset(pin, 0, sizeof(*pin));
    pin->struct_size = (uint32_t)sizeof(*pin);
    pin->format = LVMPS_TYPE_PIN_FORMAT_V1;
    pin->type_id = type_id;
    pin->type_version = ver;
    pin->content_hash = content_hash;
}

static void fill_type_target(lv_retire_target *t, const lv_type_pin *pin)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    t->type_pin = *pin;
}

static void fill_checker_target(lv_retire_target *t, const char *id,
                                uint64_t hash, uint32_t ver)
{
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    t->checker_id = id;
    t->checker_id_hash = hash;
    t->checker_version = ver;
}

static void build_type_req(lv_type_retire_request *req, const lv_type_pin *pin,
                           lv_op_id op, lv_cell_id actor,
                           const lv_retire_guard_ops *guard)
{
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    req->type_pin = *pin;
    req->op = op;
    req->actor = actor;
    req->guard = guard;
    req->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req->evidence.version = 1u;
}

static void build_checker_req(lv_type_retire_request *req, const char *id,
                              uint64_t hash, uint32_t ver, lv_op_id op,
                              lv_cell_id actor,
                              const lv_retire_guard_ops *guard)
{
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    req->checker_id = id;
    req->checker_id_hash = hash;
    req->checker_version = ver;
    req->op = op;
    req->actor = actor;
    req->guard = guard;
    req->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req->evidence.version = 1u;
}

static lv_err hold_one(const lv_retire_guard_ops *g, lv_cell_id holder,
                       const lv_retire_target *target, uint64_t count,
                       uint64_t *out_id)
{
    lv_retire_hold h;
    lv_retire_hold o;
    lv_op_id op;
    lv_err err;

    memset(&op, 0, sizeof(op));
    op.issuance_domain = M1TY_DOMAIN;
    op.boot_generation = lvmps_boot_generation();
    op.sequence = 1u;
    memset(&h, 0, sizeof(h));
    h.struct_size = (uint32_t)sizeof(h);
    h.holder = holder;
    h.op = op;
    h.target = *target;
    h.count = count;
    h.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    h.evidence.version = 1u;
    memset(&o, 0, sizeof(o));
    err = g->hold(g->ctx, &h, &o, NULL);
    if (err == LV_OK && out_id != NULL) {
        *out_id = o.hold_id;
    }
    return err;
}

static lv_err compile_view(m1ty_env *e, uint64_t type_id, uint64_t ver)
{
    lv_check_view_spec spec;
    lv_check_view_info info;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.type_id = type_id;
    spec.type_version = ver;
    spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
    spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    return e->ts->compile_check_view(e->ts->ctx, &spec, &info, &e->diag);
}

int main(void)
{
    m1ty_result r;
    m1ty_env e;
    void *gstate = NULL;
    const lv_retire_guard_ops *g = NULL;
    lv_retire_guard_config gcfg;
    const lv_type_retire_ops *tr = NULL;
    lv_kernel_plugin_env genv;
    lv_err err;
    m1ty_task holder;
    uint8_t model[8192];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record rec1;
    lv_type_record rec2;
    lv_type_record brec;
    lv_type_record tmp;
    lv_type_pin pin1;
    lv_type_pin pin2;
    lv_type_pin bpin;
    lv_retire_target t1;
    lv_retire_target t2;
    lv_retire_target tc1;
    lv_retire_target tb;
    lv_retire_target empty;
    lv_retire_query q;
    lv_type_retire_request req;
    lv_type_retire_report rep;
    lv_type_retire_stats rstats;
    lv_retire_state rstate;
    lv_retire_guard_stats gstats;
    uint64_t hold_type_id = 0u;
    uint64_t hold_ck_id = 0u;
    uint8_t *snap = NULL;
    size_t snap_len = 0u;
    lv_type_snapshot_import_result ires;
    lv_op_id op;
    lv_cell_id actor;

    memset(&r, 0, sizeof(r));
    memset(&rec1, 0, sizeof(rec1));
    memset(&rec2, 0, sizeof(rec2));
    memset(&brec, 0, sizeof(brec));
    memset(&tmp, 0, sizeof(tmp));

    err = m1ty_env_start(&e, 1, 0);
    m1ty_check(&r, "type_env_start", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return m1ty_finish(&r, "m3_lifecycle_retire_test");
    }
    tr = lvmps_type_plugin_retire_ops(e.ts_state);
    m1ty_check(&r, "type_retire_ops_resolved",
              tr != NULL && tr->api_version == LVMPS_RETIRE_API_VERSION &&
                  tr->struct_size == (uint32_t)sizeof(lv_type_retire_ops) &&
                  tr->ctx != NULL && tr->retire_type != NULL &&
                  tr->retire_checker != NULL &&
                  tr->get_retire_state != NULL && tr->stats != NULL,
              "ops=%p", (void *)tr);
    if (tr == NULL) {
        m1ty_env_stop(&e);
        return m1ty_finish(&r, "m3_lifecycle_retire_test");
    }

    genv = e.env;
    err = lvmps_retire_guard_service_create(&genv, &gstate, &g);
    m1ty_check(&r, "guard_start", err == LV_OK && g != NULL, "err=%s",
              lvmps_err_name(err));
    if (err != LV_OK || g == NULL) {
        m1ty_env_stop(&e);
        return m1ty_finish(&r, "m3_lifecycle_retire_test");
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.struct_size = (uint32_t)sizeof(gcfg);
    gcfg.arena = e.arena;
    gcfg.cells = e.cells;
    gcfg.max_holds = 64u;
    gcfg.max_holders = 64u;
    err = g->configure(g->ctx, &gcfg, NULL);
    m1ty_check(&r, "guard_configure", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    if (err != LV_OK) {
        (void)lvmps_retire_guard_service_destroy(gstate);
        m1ty_env_stop(&e);
        return m1ty_finish(&r, "m3_lifecycle_retire_test");
    }

    err = m1ty_make_task(&e, 256u, 8u, 1u, &holder);
    m1ty_check(&r, "make_holder", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    actor = holder.cell;

    /* ---- create two versions of one user type (v2 supersedes v1) ---- */
    err = m2ty_model("ret", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5101), 0x5101u, "ret",
                                     1u, 0u, NULL, model, mlen, mhash, NULL,
                                     NULL, &rec1);
    }
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, UINT64_C(0x5101), 0x5101u, "ret",
                                     2u, 0u, NULL, model, mlen, mhash, NULL,
                                     NULL, &rec2);
    }
    m1ty_check(&r, "register_two_versions",
              err == LV_OK && rec1.type_version == 1u &&
                  rec2.type_version == 2u &&
                  rec1.checker.checker_id != NULL &&
                  rec2.checker.checker_id != NULL &&
                  strcmp(rec1.checker.checker_id,
                         rec2.checker.checker_id) != 0,
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    if (err != LV_OK) {
        (void)lvmps_retire_guard_service_destroy(gstate);
        m1ty_env_stop(&e);
        return m1ty_finish(&r, "m3_lifecycle_retire_test");
    }
    fill_type_pin(&pin1, UINT64_C(0x5101), 1u, rec1.content_hash);
    fill_type_pin(&pin2, UINT64_C(0x5101), 2u, rec2.content_hash);
    fill_type_target(&t1, &pin1);
    fill_type_target(&t2, &pin2);
    fill_checker_target(&tc1, rec1.checker.checker_id,
                        rec1.checker.checker_id_hash,
                        rec1.checker.checker_version);
    memset(&empty, 0, sizeof(empty));
    empty.struct_size = (uint32_t)sizeof(empty);

    /* ---- snapshot taken before retirement ---- */
    err = (m2ty_export(&e, &snap, &snap_len, NULL) == LV_OK)
              ? (compile_view(&e, UINT64_C(0x5101), 1u) == LV_OK
                     ? LV_OK
                     : LV_E_INTERNAL)
              : LV_E_INTERNAL;
    m1ty_check(&r, "pre_retire_snapshot_and_view",
              err == LV_OK && snap != NULL && snap_len > 0u,
              "err=%s", lvmps_err_name(err));

    /* ---- guard: empty query, hold TYPE v1, hold CHECKER v1 ---- */
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    err = g->query(g->ctx, &empty, &q, NULL);
    m1ty_check(&r, "guard_empty_query",
              err == LV_OK && q.live_holds == 0u && q.live_refs == 0u &&
                  q.holders == 0u,
              "err=%s holds=%llu", lvmps_err_name(err),
              (unsigned long long)q.live_holds);
    err = hold_one(g, actor, &t1, 2u, &hold_type_id);
    m1ty_check(&r, "guard_hold_type",
              err == LV_OK && hold_type_id != 0u, "err=%s",
              lvmps_err_name(err));
    err = g->query(g->ctx, &t1, &q, NULL);
    m1ty_check(&r, "guard_query_type",
              err == LV_OK && q.live_holds == 1u && q.live_refs == 2u &&
                  q.holders == 1u && q.by_kind[LV_RETIRE_TARGET_TYPE] == 2u,
              "err=%s holds=%llu refs=%llu", lvmps_err_name(err),
              (unsigned long long)q.live_holds,
              (unsigned long long)q.live_refs);

    /* ---- retire_type: base / current / unknown / no guard / refs ---- */
    err = e.ts->get_type(e.ts->ctx, LV_BASE_TYPE_MEMORY, 1u, &brec, &e.diag);
    if (err != LV_OK) {
        m1ty_check(&r, "get_base_type", 0, "err=%s", lvmps_err_name(err));
    }
    fill_type_pin(&bpin, LV_BASE_TYPE_MEMORY, 1u, brec.content_hash);
    fill_type_target(&tb, &bpin);
    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &bpin, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_base_type_refused",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &pin2, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_current_type_refused",
              err == LV_E_NOT_READY &&
                  e.diag.reason == LV_REASON_NOT_READY &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_CURRENT) &&
                  rep.tombstone == 0u,
              "err=%s detail=%s tombstone=%llu", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?",
              (unsigned long long)rep.tombstone);

    {
        lv_type_pin ghost_pin;
        fill_type_pin(&ghost_pin, UINT64_C(0x5199), 1u, UINT64_C(0x1234));
        (void)lvmps_gate_op_id(e.gate, &op);
        build_type_req(&req, &ghost_pin, op, actor, g);
        memset(&rep, 0, sizeof(rep));
        rep.struct_size = (uint32_t)sizeof(rep);
        err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
        m1ty_check(&r, "retire_unknown_type",
                  err == LV_E_OUT_OF_SCOPE &&
                      e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                      M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_UNKNOWN),
                  "err=%s reason=%s detail=%s", lvmps_err_name(err),
                  lvmps_reason_name(e.diag.reason),
                  e.diag.detail ? e.diag.detail : "?");
    }
    /* missing guard fails closed (no guard query is attempted) */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &pin1, op, actor, NULL);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_missing_guard",
              err == LV_E_NOT_READY &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_GUARD),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* v1 with a live TYPE hold -> E_DRAINING/retire.refs, no tombstone */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &pin1, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_type_live_refs",
              err == LV_E_DRAINING &&
                  e.diag.reason == LV_REASON_NOT_READY &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_REFS) &&
                  rep.live_refs == 2u && rep.tombstone == 0u,
              "err=%s detail=%s live_refs=%llu", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?",
              (unsigned long long)rep.live_refs);
    memset(&rstate, 0, sizeof(rstate));
    rstate.struct_size = (uint32_t)sizeof(rstate);
    err = tr->get_retire_state(tr->ctx, &t1, &rstate, &e.diag);
    m1ty_check(&r, "retire_state_refs_not_retired",
              err == LV_OK && rstate.retired == 0u &&
                  rstate.registered == 1u && rstate.current == 0u &&
                  rstate.live_refs == 2u,
              "err=%s retired=%u registered=%u live=%llu",
              lvmps_err_name(err), rstate.retired, rstate.registered,
              (unsigned long long)rstate.live_refs);
    /* release TYPE hold; double release is stale */
    err = g->release(g->ctx, hold_type_id, NULL);
    m1ty_check(&r, "guard_release", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    err = g->release(g->ctx, hold_type_id, &e.diag);
    m1ty_check(&r, "guard_release_repeat_stale",
              err == LV_E_STALE_HANDLE &&
                  e.diag.reason == LV_REASON_HANDLE_STALE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_HOLD),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");

    /* checker v1 still bound by non-retired type v1 -> type_binding */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_checker_req(&req, rec1.checker.checker_id,
                      rec1.checker.checker_id_hash,
                      rec1.checker.checker_version, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_checker(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_checker_type_binding",
              err == LV_E_DRAINING &&
                  e.diag.reason == LV_REASON_NOT_READY &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_TYPE_BINDING) &&
                  rep.type_bindings >= 1u && rep.tombstone == 0u,
              "err=%s detail=%s bindings=%llu", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?",
              (unsigned long long)rep.type_bindings);

    /* hold the checker version; a checker hold does not block type
     * retirement, but does block retiring the checker itself */
    err = hold_one(g, actor, &tc1, 3u, &hold_ck_id);
    m1ty_check(&r, "guard_hold_checker",
               err == LV_OK && hold_ck_id != 0u &&
                   hold_ck_id != hold_type_id,
               "err=%s", lvmps_err_name(err));

    /* retire type v1 succeeds once unreferenced */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &pin1, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_type_success",
              err == LV_OK &&
                  rep.outcome == (uint32_t)LV_RETIRE_OUTCOME_RETIRED &&
                  rep.tombstone == 1u && rep.live_refs == 0u,
              "err=%s outcome=%u tombstone=%llu detail=%s",
              lvmps_err_name(err), rep.outcome,
              (unsigned long long)rep.tombstone,
              e.diag.detail ? e.diag.detail : "?");
    memset(&rstate, 0, sizeof(rstate));
    rstate.struct_size = (uint32_t)sizeof(rstate);
    err = tr->get_retire_state(tr->ctx, &t1, &rstate, &e.diag);
    m1ty_check(&r, "retire_state_type",
              err == LV_OK && rstate.retired == 1u &&
                  rstate.registered == 1u && rstate.current == 0u &&
                  rstate.live_refs == 0u && rstate.retired_at.ns != 0u,
              "err=%s retired=%u registered=%u current=%u",
              lvmps_err_name(err), rstate.retired, rstate.registered,
              rstate.current);
    /* idempotent repeat */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_type_req(&req, &pin1, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_type(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_type_idempotent",
              err == LV_OK &&
                  rep.outcome ==
                      (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED &&
                  rep.tombstone == 1u,
              "err=%s outcome=%u", lvmps_err_name(err), rep.outcome);

    /* re-registering the retired type version is rejected (tombstone) */
    err = m2ty_add_versioned_pair(&e, UINT64_C(0x5101), 0x5101u, "ret", 1u,
                                  0u, NULL, model, mlen, mhash, NULL, NULL,
                                  &tmp);
    m1ty_check(&r, "tombstone_blocks_reregister_type",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_RETIRED),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* checker v1 still has a live CHECKER hold -> refs before bindings */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_checker_req(&req, rec1.checker.checker_id,
                      rec1.checker.checker_id_hash,
                      rec1.checker.checker_version, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_checker(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_checker_live_refs",
              err == LV_E_DRAINING &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_REFS) &&
                  rep.live_refs == 3u && rep.tombstone == 0u,
              "err=%s detail=%s live_refs=%llu", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?",
              (unsigned long long)rep.live_refs);
    err = g->release(g->ctx, hold_ck_id, NULL);
    m1ty_check(&r, "guard_release_checker", err == LV_OK, "err=%s",
              lvmps_err_name(err));
    (void)lvmps_gate_op_id(e.gate, &op);
    build_checker_req(&req, rec1.checker.checker_id,
                      rec1.checker.checker_id_hash,
                      rec1.checker.checker_version, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_checker(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_checker_success",
              err == LV_OK &&
                  rep.outcome == (uint32_t)LV_RETIRE_OUTCOME_RETIRED &&
                  rep.tombstone == 1u && rep.live_refs == 0u &&
                  rep.type_bindings == 0u,
              "err=%s outcome=%u bindings=%llu detail=%s",
              lvmps_err_name(err), rep.outcome,
              (unsigned long long)rep.type_bindings,
              e.diag.detail ? e.diag.detail : "?");
    (void)lvmps_gate_op_id(e.gate, &op);
    build_checker_req(&req, rec1.checker.checker_id,
                      rec1.checker.checker_id_hash,
                      rec1.checker.checker_version, op, actor, g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_checker(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_checker_idempotent",
              err == LV_OK &&
                  rep.outcome ==
                      (uint32_t)LV_RETIRE_OUTCOME_ALREADY_RETIRED &&
                  rep.tombstone == 1u,
              "err=%s outcome=%u", lvmps_err_name(err), rep.outcome);

    /* base checker cannot be user-retired */
    (void)lvmps_gate_op_id(e.gate, &op);
    build_checker_req(&req, LVMPS_BASE_CHECKER_MEMORY_ID, 0u, 1u, op, actor,
                      g);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = tr->retire_checker(tr->ctx, &req, &rep, &e.diag);
    m1ty_check(&r, "retire_base_checker_refused",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_KERNEL_MATERIAL),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* re-registering the retired checker version is rejected */
    {
        lv_checker_record ckrec;
        memset(&ckrec, 0, sizeof(ckrec));
        err = m2ty_register_checker(&e, rec1.checker.checker_id,
                                    rec1.checker.checker_version,
                                    UINT64_C(0x5101), 1u, 0u, NULL, NULL,
                                    &ckrec);
    }
    m1ty_check(&r, "tombstone_blocks_reregister_checker",
              err == LV_E_OUT_OF_SCOPE &&
                  e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_RETIRED),
              "err=%s reason=%s detail=%s", lvmps_err_name(err),
              lvmps_reason_name(e.diag.reason),
              e.diag.detail ? e.diag.detail : "?");

    /* tombstone blocks new pin, new view compile and snapshot resurrection;
     * v2 and its view remain usable (multi-version coexistence). */
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    err = e.ts->verify_type_pin(e.ts->ctx, &pin1, &tmp, &e.diag);
    m1ty_check(&r, "tombstone_blocks_pin_v1",
              err == LV_E_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_RETIRED),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = e.ts->verify_type_pin(e.ts->ctx, &pin2, &tmp, &e.diag);
    m1ty_check(&r, "v2_pin_still_verifies",
              err == LV_OK && tmp.type_version == 2u, "err=%s",
              lvmps_err_name(err));
    err = compile_view(&e, UINT64_C(0x5101), 1u);
    m1ty_check(&r, "tombstone_blocks_compile_view_v1",
              err == LV_E_OUT_OF_SCOPE &&
                  M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_RETIRED),
              "err=%s detail=%s", lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    err = compile_view(&e, UINT64_C(0x5101), 2u);
    m1ty_check(&r, "v2_view_still_compiles", err == LV_OK, "err=%s detail=%s",
              lvmps_err_name(err),
              e.diag.detail ? e.diag.detail : "?");
    /* historical record retained for audit */
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    err = e.ts->get_type(e.ts->ctx, UINT64_C(0x5101), 1u, &tmp, &e.diag);
    m1ty_check(&r, "retired_record_retained",
              err == LV_OK && tmp.type_version == 1u, "err=%s",
              lvmps_err_name(err));
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    err = e.ts->get_current_type(e.ts->ctx, UINT64_C(0x5101), &tmp, &e.diag);
    m1ty_check(&r, "current_still_v2",
              err == LV_OK && tmp.type_version == 2u, "err=%s ver=%llu",
              lvmps_err_name(err),
              (unsigned long long)tmp.type_version);

    /* snapshot containing retired v1/v2 records cannot resurrect them */
    if (snap != NULL) {
        memset(&ires, 0, sizeof(ires));
        ires.struct_size = (uint32_t)sizeof(ires);
        err = m2ty_import(&e, snap, snap_len, 0u, &ires);
        m1ty_check(&r, "tombstone_blocks_snapshot_resurrect",
                  err == LV_E_OUT_OF_SCOPE &&
                      e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                      M2TY_DETAIL_IS(e.diag,
                                     LVMPS_DETAIL_RETIRE_RETIRED),
                  "err=%s reason=%s detail=%s", lvmps_err_name(err),
                  lvmps_reason_name(e.diag.reason),
                  e.diag.detail ? e.diag.detail : "?");
    } else {
        m1ty_check(&r, "tombstone_blocks_snapshot_resurrect", 0,
                  "snapshot missing");
    }

    /* get_retire_state: unknown and checker */
    {
        lv_retire_target ghost;
        lv_type_pin gp;
        fill_type_pin(&gp, UINT64_C(0x5199), 1u, UINT64_C(0x1));
        fill_type_target(&ghost, &gp);
        memset(&rstate, 0, sizeof(rstate));
        rstate.struct_size = (uint32_t)sizeof(rstate);
        err = tr->get_retire_state(tr->ctx, &ghost, &rstate, &e.diag);
        m1ty_check(&r, "retire_state_unknown",
                  err == LV_E_OUT_OF_SCOPE &&
                      M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_RETIRE_UNKNOWN),
                  "err=%s detail=%s", lvmps_err_name(err),
                  e.diag.detail ? e.diag.detail : "?");
    }
    memset(&rstate, 0, sizeof(rstate));
    rstate.struct_size = (uint32_t)sizeof(rstate);
    err = tr->get_retire_state(tr->ctx, &tc1, &rstate, &e.diag);
    m1ty_check(&r, "retire_state_checker",
              err == LV_OK && rstate.retired == 1u &&
                  rstate.registered == 1u && rstate.current == 0u,
              "err=%s retired=%u registered=%u", lvmps_err_name(err),
              rstate.retired, rstate.registered);
    memset(&rstate, 0, sizeof(rstate));
    rstate.struct_size = (uint32_t)sizeof(rstate);
    err = tr->get_retire_state(tr->ctx, &t2, &rstate, &e.diag);
    m1ty_check(&r, "retire_state_v2_current",
              err == LV_OK && rstate.retired == 0u &&
                  rstate.registered == 1u && rstate.current == 1u,
              "err=%s retired=%u current=%u", lvmps_err_name(err),
              rstate.retired, rstate.current);

    /* ---- stats ---- */
    memset(&rstats, 0, sizeof(rstats));
    rstats.struct_size = (uint32_t)sizeof(rstats);
    err = tr->stats(tr->ctx, &rstats, &e.diag);
    m1ty_check(&r, "retire_stats",
              err == LV_OK && rstats.retire_calls == 11u &&
                  rstats.types_retired == 1u &&
                  rstats.checkers_retired == 1u &&
                  rstats.already_retired == 2u &&
                  rstats.rejected_refs == 2u &&
                  rstats.rejected_type_bindings == 1u &&
                  rstats.rejected_current == 1u &&
                  rstats.rejected_kernel_material == 2u &&
                  rstats.unknown_targets == 1u &&
                  rstats.resurrect_rejects == 2u,
              "err=%s calls=%llu types=%llu checkers=%llu already=%llu "
              "refs=%llu binding=%llu current=%llu kernel=%llu unknown=%llu "
              "resurrect=%llu",
              lvmps_err_name(err),
              (unsigned long long)rstats.retire_calls,
              (unsigned long long)rstats.types_retired,
              (unsigned long long)rstats.checkers_retired,
              (unsigned long long)rstats.already_retired,
              (unsigned long long)rstats.rejected_refs,
              (unsigned long long)rstats.rejected_type_bindings,
              (unsigned long long)rstats.rejected_current,
              (unsigned long long)rstats.rejected_kernel_material,
              (unsigned long long)rstats.unknown_targets,
              (unsigned long long)rstats.resurrect_rejects);
    memset(&gstats, 0, sizeof(gstats));
    gstats.struct_size = (uint32_t)sizeof(gstats);
    err = g->stats(g->ctx, &gstats, &e.diag);
    m1ty_check(&r, "guard_stats",
              err == LV_OK && gstats.live_holds == 0u &&
                  gstats.live_holders == 0u && gstats.holds == 2u &&
                  gstats.releases == 2u && gstats.stale_rejects == 1u,
              "err=%s live=%u holders=%u holds=%llu releases=%llu stale=%llu",
              lvmps_err_name(err), gstats.live_holds, gstats.live_holders,
              (unsigned long long)gstats.holds,
              (unsigned long long)gstats.releases,
              (unsigned long long)gstats.stale_rejects);

    free(snap);
    (void)lvmps_retire_guard_service_destroy(gstate);
    m1ty_env_stop(&e);
    return m1ty_finish(&r, "m3_lifecycle_retire_test");
}
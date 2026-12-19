/* M0-P14 real-ABI gate probe (admit / invoke / finish, hooks, versions).
 *
 * Public headers only: <lvmps/kernel/{gate,cell,fault,fixed_point}.h>, abi.h.
 * Independent oracle: O3 public-contract note (admit/invoke/finish, hooks,
 * versions, quota, no-lock callbacks, finish idempotency/conflict, UNKNOWN,
 * fault full fail-closed). No implementation internals or expected table.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#include "probe_common.h"

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

static _Alignas(64) unsigned char g_store[2 << 20];

typedef struct {
  pthread_mutex_t m;
  pthread_cond_t cv;
  int arrived;
  int target;
  int timeouts;
} tbarrier;

static void tbarrier_wait(tbarrier *b, int ms) {
  pthread_mutex_lock(&b->m);
  b->arrived++;
  if (b->arrived >= b->target) {
    pthread_cond_broadcast(&b->cv);
  } else {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    while (b->arrived < b->target) {
      if (pthread_cond_timedwait(&b->cv, &b->m, &ts) == ETIMEDOUT) { b->timeouts++; break; }
    }
  }
  pthread_mutex_unlock(&b->m);
}

typedef struct {
  lv_gate *gate;
  lv_cell_id cell;
  lv_gate_versions versions;
  lv_gate_request req;
  lv_gate_request helper_req;
  int mode; /* 0 allow, 1 problem, 2 undecidable, 3 non-ok status, 4 version change */
  int calls;
  int change_done;
  lv_gate_versions new_versions;
  tbarrier *bar;
  int barrier_ms;
  /* no-lock helper coordination */
  pthread_mutex_t m;
  pthread_cond_t cv;
  int in_cb;
  int helper_done;
  int helper_ok;
  int cb_timed_out;
  lv_err helper_rc;
} hook_ctx;

static lv_err hook_eval(void *vctx, const lv_gate_request *req, lv_hook_decision *out) {
  hook_ctx *c = (hook_ctx *)vctx;
  (void)req;
  memset(out, 0, sizeof(*out));
  c->calls++;
  if (c->bar) tbarrier_wait(c->bar, c->barrier_ms);
  if (c->mode == 0) {
    out->verdict = LV_TRI_LEGAL; out->status = LV_OK; out->reason = LV_REASON_NONE;
  } else if (c->mode == 1) {
    out->verdict = LV_TRI_PROBLEM; out->status = LV_OK; out->reason = LV_REASON_AUTH_DENIED;
  } else if (c->mode == 2) {
    out->verdict = LV_TRI_UNDECIDABLE; out->status = LV_OK; out->reason = LV_REASON_UNDECIDABLE;
  } else if (c->mode == 3) {
    out->verdict = LV_TRI_LEGAL; out->status = LV_E_LEASE_EXPIRED; out->reason = LV_REASON_LEASE_EXPIRED;
  } else if (c->mode == 4) {
    out->verdict = LV_TRI_LEGAL; out->status = LV_OK; out->reason = LV_REASON_NONE;
    if (!c->change_done && c->gate) {
      lv_diag d;
      (void)lvmps_gate_set_versions(c->gate, &c->cell, &c->new_versions, &d);
      c->change_done = 1;
    }
  } else {
    out->verdict = (lv_tri)99; out->status = LV_OK;
  }
  return LV_OK;
}

typedef struct {
  int calls;
} target_ctx;

static lv_err target_cb(void *vctx, const lv_ticket *ticket, const lv_gate_request *req,
                        lv_finish_report *report) {
  target_ctx *t = (target_ctx *)vctx;
  (void)ticket; (void)req;
  t->calls++;
  report->outcome = LV_FINISH_PERFORMED;
  report->target_status = LV_OK;
  return LV_OK;
}

/* target callback for the no-lock test: waits for a helper gate operation */
static lv_err target_wait_cb(void *vctx, const lv_ticket *ticket, const lv_gate_request *req,
                             lv_finish_report *report) {
  hook_ctx *c = (hook_ctx *)vctx;
  (void)ticket; (void)req;
  pthread_mutex_lock(&c->m);
  c->in_cb = 1;
  pthread_cond_broadcast(&c->cv);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += 2;
  while (!c->helper_done) {
    if (pthread_cond_timedwait(&c->cv, &c->m, &ts) == ETIMEDOUT) { c->cb_timed_out = 1; break; }
  }
  pthread_mutex_unlock(&c->m);
  report->outcome = LV_FINISH_PERFORMED;
  report->target_status = LV_OK;
  return LV_OK;
}

typedef struct {
  lv_gate *gate;
  lv_gate_request req;
  lv_ticket ticket;
  lv_err rc;
} admit_arg;

static void *admit_worker(void *arg) {
  admit_arg *a = (admit_arg *)arg;
  a->rc = lvmps_gate_admit(a->gate, &a->req, &a->ticket, NULL);
  return NULL;
}

static void *invoke_helper(void *arg) {
  hook_ctx *c = (hook_ctx *)arg;
  pthread_mutex_lock(&c->m);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += 2;
  while (!c->in_cb) {
    if (pthread_cond_timedwait(&c->cv, &c->m, &ts) == ETIMEDOUT) break;
  }
  pthread_mutex_unlock(&c->m);
  target_ctx t = {0};
  lv_finish_report rep;
  memset(&rep, 0, sizeof(rep));
  lv_diag d;
  lv_err rc = lvmps_gate_invoke(c->gate, &c->helper_req, target_cb, &t, &rep, &d);
  pthread_mutex_lock(&c->m);
  c->helper_rc = rc;
  c->helper_ok = (rc == LV_OK && t.calls == 1);
  c->helper_done = 1;
  pthread_cond_broadcast(&c->cv);
  pthread_mutex_unlock(&c->m);
  return NULL;
}

static void versions_init(lv_gate_versions *v) {
  memset(v, 0, sizeof(*v));
  v->view_epoch = 1; v->service_gen = 2; v->binding_gen = 3; v->task_gen = 4;
  v->type_version = 5; v->auth_version = 6; v->constraint_version = 7; v->disposal_version = 8;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P14", argc, argv);

  lv_arena *arena = NULL;
  lv_handle_table *handles = NULL;
  lv_cell_core *cells = NULL;
  lv_fault_log *faults = NULL;
  lv_gate *gate = NULL;
  lv_cell_id cell;
  lv_handle target;
  lv_gate_versions v1;
  memset(&cell, 0, sizeof(cell)); memset(&target, 0, sizeof(target));
  versions_init(&v1);

  lv_err ar = lvmps_arena_create(g_store, sizeof(g_store), &arena);
  lv_handle_config hcfg;
  memset(&hcfg, 0, sizeof(hcfg));
  hcfg.issuance_domain = 11; hcfg.boot_generation = lvmps_boot_generation();
  hcfg.pool_epoch = 3; hcfg.capacity = 32;
  lv_err hcr = ar == LV_OK ? lvmps_handle_table_create(arena, &hcfg, &handles) : ar;
  lv_cell_core_config ccfg;
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.arena = arena; ccfg.realm = 21; ccfg.max_cells = 8;
  lv_err ccr = (hcr == LV_OK) ? lvmps_cell_core_create(&ccfg, &cells) : hcr;
  lv_cell_spec cspec;
  memset(&cspec, 0, sizeof(cspec));
  cspec.mode = LV_MODE_RESTRICTED; cspec.max_inflight = 8; cspec.quota_units = 2; cspec.image_ref = 0x1001;
  lv_err car = (ccr == LV_OK) ? lvmps_cell_core_add(cells, &cspec, &cell) : ccr;
  lv_err t1 = (car == LV_OK) ? lvmps_cell_core_transition(cells, &cell, LV_CELL_LOADING) : car;
  lv_err t2 = (t1 == LV_OK) ? lvmps_cell_core_transition(cells, &cell, LV_CELL_READY) : t1;
  lv_err t3 = (t2 == LV_OK) ? lvmps_cell_core_transition(cells, &cell, LV_CELL_RUNNING) : t2;
  lv_handle_spec hspec;
  memset(&hspec, 0, sizeof(hspec));
  hspec.owner = cell; hspec.type = 0x22; hspec.mode = LV_MODE_RESTRICTED;
  lv_err hir = (t3 == LV_OK) ? lvmps_handle_issue(handles, &hspec, &target) : t3;
  lv_fault_log_config fcfg;
  memset(&fcfg, 0, sizeof(fcfg));
  fcfg.capacity = 8; fcfg.reserved = 0;
  lv_err fcr = (hir == LV_OK) ? lvmps_fault_log_create(arena, &fcfg, &faults) : hir;
  lv_gate_config gcfg;
  memset(&gcfg, 0, sizeof(gcfg));
  gcfg.arena = arena; gcfg.handles = handles; gcfg.cells = cells; gcfg.faults = faults;
  gcfg.issuance_domain = 11; gcfg.max_hooks = 4; gcfg.max_tickets = 16;
  gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
  lv_err gcr = (fcr == LV_OK) ? lvmps_gate_create(&gcfg, &gate) : fcr;
  hook_ctx hc;
  memset(&hc, 0, sizeof(hc));
  hc.gate = gate; hc.cell = cell; hc.versions = v1;
  pthread_mutex_init(&hc.m, NULL); pthread_cond_init(&hc.cv, NULL);
  lv_gate_hook hook;
  memset(&hook, 0, sizeof(hook));
  hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
  hook.kind = LV_GATE_HOOK_CHECK;
  hook.path_class = LV_HOOK_PATH_FAST;
  hook.id = "m0v.check";
  hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
  hook.version = 1;
  hook.ctx = &hc;
  hook.evaluate = hook_eval;
  lv_diag diag;
  lv_err hkr = (gcr == LV_OK) ? lvmps_gate_add_hook(gate, &hook, &diag) : gcr;
  lv_err vroot = (hkr == LV_OK) ? lvmps_gate_set_versions(gate, &cell, &v1, &diag) : hkr;
  probe_check(&r, "G0_setup", ar == LV_OK && hcr == LV_OK && ccr == LV_OK && car == LV_OK &&
              t1 == LV_OK && t2 == LV_OK && t3 == LV_OK && hir == LV_OK && fcr == LV_OK &&
              gcr == LV_OK && hkr == LV_OK && vroot == LV_OK,
              "arena=%s handles=%s cells=%s add=%s running=%s/%s/%s issue=%s fault=%s gate=%s hook=%s versions=%s",
              lvmps_err_name(ar), lvmps_err_name(hcr), lvmps_err_name(ccr), lvmps_err_name(car),
              lvmps_err_name(t1), lvmps_err_name(t2), lvmps_err_name(t3), lvmps_err_name(hir),
              lvmps_err_name(fcr), lvmps_err_name(gcr), lvmps_err_name(hkr), lvmps_err_name(vroot));
  if (vroot != LV_OK) return probe_run_finish(&r);

  /* build a request from cell to target */
  #define BUILD_REQ(dst, cost, vers) do { \
      memset(&(dst), 0, sizeof(dst)); \
      (void)lvmps_gate_op_id(gate, &(dst).op); \
      (dst).actor = cell; (dst).target = target; (dst).target_type = 0; \
      (dst).mode = LV_MODE_RESTRICTED; (dst).effect_kind = LV_EFFECT_NONE; \
      (dst).reserved_units = (cost); (dst).versions = (vers); \
      (void)lvmps_clock_mono(&(dst).deadline); (dst).deadline.ns += 60000000000ULL; \
      (dst).disposal_ref = 0; (dst).flags = 0; (dst).reserved = 0; \
    } while (0)

  uint32_t faults_before = 0, faults_after = 0;
  lv_gate_stats stats;
  memset(&stats, 0, sizeof(stats));

  /* G1: allow path via invoke: target exactly once, settled, no fault */
  {
    lv_gate_request req;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(req, 1, v1);
    hc.mode = 0; hc.bar = NULL;
    lvmps_fault_count(faults, &faults_before);
    lv_err rc = lvmps_gate_invoke(gate, &req, target_cb, &tc, &rep, &diag);
    lvmps_fault_count(faults, &faults_after);
    lvmps_gate_stats(gate, &stats);
    int ok = rc == LV_OK && tc.calls == 1 && rep.outcome == LV_FINISH_PERFORMED &&
             faults_after == faults_before && stats.in_flight == 0 &&
             stats.reserved_units == 0 && stats.admitted >= 1 && stats.finished >= 1;
    probe_check(&r, "G1_invoke_allow_once", ok,
                "rc=%s callbacks=%d outcome=%u faults=%u->%u in_flight=%llu reserved=%llu admitted=%llu",
                lvmps_err_name(rc), tc.calls, rep.outcome, faults_before, faults_after,
                (unsigned long long)stats.in_flight, (unsigned long long)stats.reserved_units,
                (unsigned long long)stats.admitted);
  }

  /* G2: deny => zero target callback, zero reservation, fault fact recorded */
  {
    lv_gate_request req;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(req, 2, v1);
    hc.mode = 1; hc.bar = NULL;
    lvmps_fault_count(faults, &faults_before);
    lv_err rc = lvmps_gate_invoke(gate, &req, target_cb, &tc, &rep, &diag);
    lvmps_fault_count(faults, &faults_after);
    lvmps_gate_stats(gate, &stats);
    lv_fault_record fact;
    memset(&fact, 0, sizeof(fact));
    lv_err gr = faults_after > faults_before ? lvmps_fault_get(faults, faults_after - 1, &fact) : LV_E_INTERNAL;
    int ok = rc != LV_OK && rc != LV_E_STALE_HANDLE && tc.calls == 0 &&
             rep.outcome == LV_FINISH_NOT_PERFORMED &&
             faults_after == faults_before + 1 && gr == LV_OK &&
             fact.phase == LV_FAULT_PHASE_BLOCKED && fact.mode == LV_MODE_RESTRICTED &&
             fact.actual_disposition == LV_FAULT_DISPOSITION_BLOCK &&
             stats.in_flight == 0 && stats.reserved_units == 0;
    probe_check(&r, "G2_deny_zero_callback_fault_fact", ok,
                "rc=%s callbacks=%d faults=%u->%u phase=%u disp=%u in_flight=%llu",
                lvmps_err_name(rc), tc.calls, faults_before, faults_after, fact.phase,
                fact.actual_disposition, (unsigned long long)stats.in_flight);
  }

  /* G3: undecidable => distinct rejection, zero callback, no reservation */
  {
    lv_gate_request req;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(req, 1, v1);
    hc.mode = 2; hc.bar = NULL;
    lvmps_fault_count(faults, &faults_before);
    lv_err rc = lvmps_gate_invoke(gate, &req, target_cb, &tc, &rep, &diag);
    lvmps_fault_count(faults, &faults_after);
    lvmps_gate_stats(gate, &stats);
    int ok = rc == LV_E_UNJUDGED && tc.calls == 0 &&
             faults_after == faults_before + 1 && stats.in_flight == 0 &&
             stats.reserved_units == 0;
    probe_check(&r, "G3_undecidable_zero_callback", ok,
                "rc=%s callbacks=%d faults=%u->%u in_flight=%llu",
                lvmps_err_name(rc), tc.calls, faults_before, faults_after,
                (unsigned long long)stats.in_flight);
  }

  /* G4: hook non-OK status fails closed with that status; zero callback */
  {
    lv_gate_request req;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(req, 1, v1);
    hc.mode = 3; hc.bar = NULL;
    lv_err rc = lvmps_gate_invoke(gate, &req, target_cb, &tc, &rep, &diag);
    probe_check(&r, "G4_hook_error_fail_closed", rc == LV_E_LEASE_EXPIRED && tc.calls == 0 &&
                rep.outcome == LV_FINISH_NOT_PERFORMED,
                "rc=%s callbacks=%d reason=%s", lvmps_err_name(rc), tc.calls,
                lvmps_reason_name(diag.reason));
  }

  /* G5: quota exhaustion via admit (reservation held across finish) */
  {
    lv_gate_request rq1, rq2;
    lv_ticket tk1, tk2;
    BUILD_REQ(rq1, 2, v1);
    BUILD_REQ(rq2, 2, v1);
    hc.mode = 0; hc.bar = NULL;
    memset(&tk1, 0, sizeof(tk1)); memset(&tk2, 0, sizeof(tk2));
    lv_err a1 = lvmps_gate_admit(gate, &rq1, &tk1, &diag);
    lv_err a2 = lvmps_gate_admit(gate, &rq2, &tk2, &diag);
    lvmps_gate_stats(gate, &stats);
    uint64_t inflight_held = stats.in_flight, reserved_held = stats.reserved_units;
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED;
    rep.target_status = LV_OK;
    lv_err fin = a1 == LV_OK ? lvmps_gate_finish(gate, &tk1, &rep, &diag) : a1;
    lvmps_gate_stats(gate, &stats);
    int ok = a1 == LV_OK && a2 == LV_E_POOL_FULL && tk2.ticket_id == 0 &&
             inflight_held == 1 && reserved_held == 2 && fin == LV_OK &&
             stats.in_flight == 0 && stats.reserved_units == 0;
    probe_check(&r, "G5_quota_exhaustion_reservation", ok,
                "admit1=%s admit2=%s inflight_held=%llu reserved_held=%llu finish=%s after_inflight=%llu",
                lvmps_err_name(a1), lvmps_err_name(a2), (unsigned long long)inflight_held,
                (unsigned long long)reserved_held, lvmps_err_name(fin),
                (unsigned long long)stats.in_flight);
  }

  /* G6: concurrent admit with quota=1: exactly one winner (check+reserve atomic) */
  {
    /* Use a dedicated cell with quota 1 to keep the main env quota untouched. */
    lv_cell_spec s2;
    memset(&s2, 0, sizeof(s2));
    s2.mode = LV_MODE_RESTRICTED; s2.max_inflight = 4; s2.quota_units = 2; s2.image_ref = 0x1002;
    lv_cell_id c2;
    memset(&c2, 0, sizeof(c2));
    lv_err cadd = lvmps_cell_core_add(cells, &s2, &c2);
    lv_err tr = cadd == LV_OK ? lvmps_cell_core_transition(cells, &c2, LV_CELL_LOADING) : cadd;
    tr = tr == LV_OK ? lvmps_cell_core_transition(cells, &c2, LV_CELL_READY) : tr;
    tr = tr == LV_OK ? lvmps_cell_core_transition(cells, &c2, LV_CELL_RUNNING) : tr;
    lv_handle h2;
    memset(&h2, 0, sizeof(h2));
    lv_handle_spec hs2;
    memset(&hs2, 0, sizeof(hs2));
    hs2.owner = c2; hs2.type = 0x22; hs2.mode = LV_MODE_RESTRICTED;
    lv_err hi2 = tr == LV_OK ? lvmps_handle_issue(handles, &hs2, &h2) : tr;
    lv_err sv2 = hi2 == LV_OK ? lvmps_gate_set_versions(gate, &c2, &v1, &diag) : hi2;
    tbarrier bar;
    memset(&bar, 0, sizeof(bar));
    pthread_mutex_init(&bar.m, NULL); pthread_cond_init(&bar.cv, NULL);
    bar.target = 2;
    /* quota 2, cost 2: two concurrent admits; only one can hold 2 units */
    lv_gate_request rqs[2];
    admit_arg args[2];
    pthread_t th[2];
    int setup_ok = cadd == LV_OK && tr == LV_OK && hi2 == LV_OK && sv2 == LV_OK;
    for (int i = 0; i < 2; ++i) {
      memset(&rqs[i], 0, sizeof(rqs[i]));
      (void)lvmps_gate_op_id(gate, &rqs[i].op);
      rqs[i].actor = c2; rqs[i].target = h2; rqs[i].mode = LV_MODE_RESTRICTED;
      rqs[i].effect_kind = LV_EFFECT_NONE; rqs[i].reserved_units = 2;
      rqs[i].versions = v1; (void)lvmps_clock_mono(&rqs[i].deadline);
      rqs[i].deadline.ns += 60000000000ULL;
      args[i].gate = gate; args[i].req = rqs[i]; args[i].rc = LV_E_INTERNAL;
      memset(&args[i].ticket, 0, sizeof(args[i].ticket));
    }
    hc.mode = 0; hc.bar = &bar; hc.barrier_ms = 800;
    for (int i = 0; i < 2; ++i) pthread_create(&th[i], NULL, admit_worker, &args[i]);
    for (int i = 0; i < 2; ++i) pthread_join(th[i], NULL);
    hc.bar = NULL;
    int wins = (args[0].rc == LV_OK) + (args[1].rc == LV_OK);
    lvmps_gate_stats(gate, &stats);
    int loss_ok = 1;
    for (int i = 0; i < 2; ++i)
      if (args[i].rc != LV_OK && args[i].rc != LV_E_POOL_FULL) loss_ok = 0;
    int ok = setup_ok && wins == 1 && loss_ok && bar.arrived == 2 && bar.timeouts == 0 &&
             stats.in_flight <= 1;
    probe_check(&r, "G6_concurrent_admit_atomic", ok,
                "wins=%d rcs=%s/%s barrier_arrived=%d timeouts=%d in_flight=%llu",
                wins, lvmps_err_name(args[0].rc), lvmps_err_name(args[1].rc),
                bar.arrived, bar.timeouts, (unsigned long long)stats.in_flight);
    /* release winner */
    for (int i = 0; i < 2; ++i) {
      if (args[i].rc == LV_OK) {
        lv_finish_report rep;
        memset(&rep, 0, sizeof(rep));
        rep.outcome = LV_FINISH_PERFORMED; rep.target_status = LV_OK;
        (void)lvmps_gate_finish(gate, &args[i].ticket, &rep, &diag);
      }
    }
    pthread_mutex_destroy(&bar.m); pthread_cond_destroy(&bar.cv);
  }

  /* G7: target callback runs outside gate lock (helper invoke must complete) */
  {
    lv_gate_request rq, hrq;
    BUILD_REQ(rq, 1, v1);
    BUILD_REQ(hrq, 1, v1);
    hc.mode = 0; hc.bar = NULL;
    hc.helper_req = hrq;
    hc.in_cb = 0; hc.helper_done = 0; hc.helper_ok = 0; hc.cb_timed_out = 0;
    hc.helper_rc = LV_E_INTERNAL;
    pthread_t helper;
    pthread_create(&helper, NULL, invoke_helper, &hc);
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    lv_err rc = lvmps_gate_invoke(gate, &rq, target_wait_cb, &hc, &rep, &diag);
    pthread_join(helper, NULL);
    lvmps_gate_stats(gate, &stats);
    int ok = rc == LV_OK && !hc.cb_timed_out && hc.helper_ok &&
             hc.helper_rc == LV_OK && stats.in_flight == 0;
    probe_check(&r, "G7_no_lock_during_callback", ok,
                "main_rc=%s helper_rc=%s helper_ok=%d timed_out=%d in_flight=%llu",
                lvmps_err_name(rc), lvmps_err_name(hc.helper_rc), hc.helper_ok,
                hc.cb_timed_out, (unsigned long long)stats.in_flight);
  }

  /* G8: hook changes installed versions -> commit revalidation rejects with
   * E_CONSTRAINT_CHANGED, no ticket, no reservation, target not called; then
   * restoring versions allows admission. */
  {
    lv_gate_request rq;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(rq, 1, v1);
    lv_gate_versions v2 = v1;
    v2.view_epoch = 99;
    hc.mode = 4; hc.bar = NULL; hc.change_done = 0; hc.new_versions = v2;
    lv_err rc = lvmps_gate_invoke(gate, &rq, target_cb, &tc, &rep, &diag);
    lv_reason reject_reason = diag.reason;
    lvmps_gate_stats(gate, &stats);
    lv_err restore = lvmps_gate_set_versions(gate, &cell, &v1, &diag);
    hc.mode = 0;
    target_ctx tc2 = {0};
    lv_err rc2 = lvmps_gate_invoke(gate, &rq, target_cb, &tc2, &rep, &diag);
    lvmps_gate_stats(gate, &stats);
    int ok = rc == LV_E_CONSTRAINT_CHANGED && tc.calls == 0 &&
             reject_reason == LV_REASON_VERSION_MISMATCH && stats.in_flight == 0 &&
             stats.reserved_units == 0 && restore == LV_OK && rc2 == LV_OK && tc2.calls == 1;
    probe_check(&r, "G8_version_change_at_commit", ok,
                "rc=%s reason=%s callbacks=%d restore=%s retry=%s callbacks2=%d inflight=%llu",
                lvmps_err_name(rc), lvmps_reason_name(reject_reason), tc.calls,
                lvmps_err_name(restore), lvmps_err_name(rc2), tc2.calls,
                (unsigned long long)stats.in_flight);
  }

  /* G9: finish idempotent/conflict and UNKNOWN outcome fault/release */
  {
    lv_gate_request rq;
    lv_ticket tk;
    BUILD_REQ(rq, 1, v1);
    hc.mode = 0;
    memset(&tk, 0, sizeof(tk));
    lv_err ad = lvmps_gate_admit(gate, &rq, &tk, &diag);
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    rep.outcome = LV_FINISH_PERFORMED; rep.target_status = LV_OK;
    lv_err f1 = lvmps_gate_finish(gate, &tk, &rep, &diag);
    lv_err f2 = lvmps_gate_finish(gate, &tk, &rep, &diag);
    lv_finish_report rep_diff = rep;
    rep_diff.outcome = LV_FINISH_UNKNOWN;
    lv_err f3 = lvmps_gate_finish(gate, &tk, &rep_diff, &diag);
    lv_err f3_reason = diag.reason;
    lvmps_gate_stats(gate, &stats);
    int inflight_after_first = stats.in_flight == 0 && stats.reserved_units == 0;
    /* UNKNOWN outcome: fault phase UNKNOWN plus reservation released */
    lv_gate_request rq2;
    lv_ticket tk2;
    BUILD_REQ(rq2, 1, v1);
    memset(&tk2, 0, sizeof(tk2));
    lvmps_fault_count(faults, &faults_before);
    lv_err ad2 = lvmps_gate_admit(gate, &rq2, &tk2, &diag);
    lv_finish_report unk;
    memset(&unk, 0, sizeof(unk));
    unk.outcome = LV_FINISH_UNKNOWN;
    lv_err fu = lvmps_gate_finish(gate, &tk2, &unk, &diag);
    lvmps_fault_count(faults, &faults_after);
    lvmps_gate_stats(gate, &stats);
    lv_fault_record fact;
    memset(&fact, 0, sizeof(fact));
    lv_err gr = faults_after > faults_before ? lvmps_fault_get(faults, faults_after - 1, &fact) : LV_E_INTERNAL;
    int ok = ad == LV_OK && f1 == LV_OK && f2 == LV_OK && f3 == LV_E_TYPE_MISMATCH &&
             f3_reason == LV_REASON_FINISH_CONFLICT && inflight_after_first &&
             ad2 == LV_OK && fu == LV_OK && faults_after == faults_before + 1 &&
             gr == LV_OK && fact.phase == LV_FAULT_PHASE_UNKNOWN &&
             stats.in_flight == 0 && stats.reserved_units == 0;
    probe_check(&r, "G9_finish_idempotent_conflict_unknown", ok,
                "admit=%s finish1=%s finish2=%s diff_report=%s reason=%s unknown=%s fault_phase=%u inflight=%llu",
                lvmps_err_name(ad), lvmps_err_name(f1), lvmps_err_name(f2),
                lvmps_err_name(f3), lvmps_reason_name(f3_reason), lvmps_err_name(fu),
                fact.phase, (unsigned long long)stats.in_flight);
  }

  /* G10: fault log full => rejection still fails closed and reports
   * FAULT_UNRECORDED + stats.fault_emit_failures; no target callback. */
  {
    /* fill the fault log with valid facts */
    lv_gate_stats before_stats;
    memset(&before_stats, 0, sizeof(before_stats));
    lvmps_gate_stats(gate, &before_stats);
    uint32_t fcount = 0;
    lvmps_fault_count(faults, &fcount);
    lv_fault_record in;
    memset(&in, 0, sizeof(in));
    in.subject = cell; in.mode = LV_MODE_RESTRICTED; in.phase = LV_FAULT_PHASE_BLOCKED;
    in.reason = LV_REASON_AUTH_DENIED; in.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
    in.actual_disposition = LV_FAULT_DISPOSITION_BLOCK; in.flags = 0;
    in.evidence.kind = LV_EVIDENCE_VERDICT; in.evidence.data = (const uint8_t *)"fill"; in.evidence.len = 4;
    while (fcount < 8) {
      lv_err er = lvmps_fault_emit(faults, &in, &diag);
      if (er != LV_OK) break;
      fcount++;
    }
    lv_gate_request rq;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(rq, 1, v1);
    hc.mode = 1; hc.bar = NULL;
    lv_err rc = lvmps_gate_invoke(gate, &rq, target_cb, &tc, &rep, &diag);
    lvmps_gate_stats(gate, &stats);
    uint32_t f_after = 0;
    lvmps_fault_count(faults, &f_after);
    int ok = fcount == 8 && rc != LV_OK && tc.calls == 0 &&
             (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0 &&
             stats.fault_emit_failures == before_stats.fault_emit_failures + 1 &&
             f_after == 8 && stats.in_flight == 0;
    probe_check(&r, "G10_fault_full_fail_closed_unrecorded", ok,
                "fault_count=%u rc=%s callbacks=%d unrecorded_flag=%d emit_failures=%llu->%llu",
                f_after, lvmps_err_name(rc), tc.calls,
                (diag.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0,
                (unsigned long long)before_stats.fault_emit_failures,
                (unsigned long long)stats.fault_emit_failures);
  }

  /* G11: expired deadline fails closed with E_LEASE_EXPIRED; zero callback */
  {
    lv_gate_request rq;
    target_ctx tc = {0};
    lv_finish_report rep;
    memset(&rep, 0, sizeof(rep));
    BUILD_REQ(rq, 1, v1);
    (void)lvmps_clock_mono(&rq.deadline);
    hc.mode = 0;
    lv_err rc = lvmps_gate_invoke(gate, &rq, target_cb, &tc, &rep, &diag);
    probe_check(&r, "G11_expired_deadline_rejected", rc == LV_E_LEASE_EXPIRED && tc.calls == 0 &&
                rep.outcome == LV_FINISH_NOT_PERFORMED,
                "rc=%s reason=%s callbacks=%d", lvmps_err_name(rc),
                lvmps_reason_name(diag.reason), tc.calls);
  }

  return probe_run_finish(&r);
}

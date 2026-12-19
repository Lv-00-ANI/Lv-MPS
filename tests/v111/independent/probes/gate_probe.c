#include "probe_common.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
  int calls;
  int effect_calls;
  uint64_t ticket_seen;
  const char *file;
} effect_ctx;

static int effect_cb(void *ctx, uint64_t ticket, const probe_request *req) {
  (void)req;
  effect_ctx *e = (effect_ctx *)ctx;
  e->effect_calls++;
  e->ticket_seen = ticket;
  if (e->file) {
    FILE *f = fopen(e->file, "ab");
    if (f) { fputc('E', f); fclose(f); }
  }
  return 0;
}

static int effect_fail_cb(void *ctx, uint64_t ticket, const probe_request *req) {
  (void)ticket; (void)req;
  ((effect_ctx *)ctx)->effect_calls++;
  return 1;
}

static int file_size(const char *p) {
  FILE *f = fopen(p, "rb");
  if (!f) return 0;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fclose(f);
  return (int)n;
}

typedef struct {
  probe_decision dec;
  const char *reason;
  int calls;
  pthread_mutex_t m;
  struct barrier *bar;
  int barrier_ms;
} decide_ctx;

typedef struct barrier {
  pthread_mutex_t m;
  pthread_cond_t cv;
  int arrived;
  int target;
  int timeouts;
} barrier_t;

static void barrier_wait(barrier_t *b, int timeout_ms) {
  pthread_mutex_lock(&b->m);
  b->arrived++;
  if (b->arrived >= b->target) {
    pthread_cond_broadcast(&b->cv);
  } else {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    while (b->arrived < b->target) {
      int rc = pthread_cond_timedwait(&b->cv, &b->m, &ts);
      if (rc == ETIMEDOUT) { b->timeouts++; break; }
    }
  }
  pthread_mutex_unlock(&b->m);
}

static probe_decision decide_cb(void *ctx, const probe_request *req, const char **reason) {
  decide_ctx *d = (decide_ctx *)ctx;
  (void)req;
  pthread_mutex_lock(&d->m);
  d->calls++;
  pthread_mutex_unlock(&d->m);
  if (d->bar) barrier_wait(d->bar, d->barrier_ms);
  *reason = d->reason;
  return d->dec;
}

static void request_init(probe_request *req, probe_handle target, uint32_t cost) {
  memset(req, 0, sizeof(*req));
  req->op = "probe.op";
  req->target = target;
  req->mode = PROBE_MODE_RESTRICTED;
  req->cost = cost;
}

static void decide_ctx_init(decide_ctx *d, probe_decision dec, const char *reason) {
  memset(d, 0, sizeof(*d));
  d->dec = dec;
  d->reason = reason;
  pthread_mutex_init(&d->m, NULL);
}

static void decide_ctx_destroy(decide_ctx *d) { pthread_mutex_destroy(&d->m); }

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P03", argc, argv);
  const probe_api *api = probe_api_get();
  const probe_gate_api *G = &api->gate;
  const probe_fault_api *F = &api->fault;
  const char *eff_file = "/tmp/lvmps-m0v-gate-effects.log";
  remove(eff_file);

  /* G1: allow path: begin -> commit callback once -> settle */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request req;
    request_init(&req, (probe_handle){0}, 1);
    probe_rc crc = G->gate_create(2, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t = 0;
    probe_rc brc = G->gate_begin(g, &req, &t);
    probe_rc cm = G->gate_commit(g, t, effect_cb, &e);
    size_t inflight_mid = G->gate_inflight(g);
    probe_rc st = G->gate_settle(g, t, cm);
    size_t inflight = G->gate_inflight(g), avail = G->gate_available(g);
    int ok = crc == PROBE_OK && brc == PROBE_OK && t != 0 && cm == PROBE_OK &&
             e.effect_calls == 1 && inflight_mid >= 1 && st == PROBE_OK &&
             inflight == 0 && avail == 2 && file_size(eff_file) == 1;
    probe_check(&r, "G1_allow_once", ok,
                "begin=%s commit=%s callbacks=%d inflight_mid=%zu settle=%s inflight=%zu avail=%zu file=%d",
                probe_rc_str(brc), probe_rc_str(cm), e.effect_calls, inflight_mid,
                probe_rc_str(st), inflight, avail, file_size(eff_file));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    remove(eff_file);
  }

  /* G2: deny => zero callback, zero effect, ticket unusable */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_DENY, "probe-deny");
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request req;
    request_init(&req, (probe_handle){0}, 2);
    probe_rc crc = G->gate_create(2, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t = 12345;
    probe_rc brc = G->gate_begin(g, &req, &t);
    probe_rc cm = G->gate_commit(g, t, effect_cb, &e);
    size_t inflight = G->gate_inflight(g);
    int ok = crc == PROBE_OK && brc == PROBE_EDENIED && e.effect_calls == 0 &&
             cm != PROBE_OK && inflight == 0 && file_size(eff_file) == 0 &&
             G->gate_available(g) == 2;
    probe_check(&r, "G2_deny_zero_callback", ok,
                "begin=%s commit=%s callbacks=%d inflight=%zu file=%d",
                probe_rc_str(brc), probe_rc_str(cm), e.effect_calls, inflight,
                file_size(eff_file));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    remove(eff_file);
  }

  /* G3: unknown => distinct reason, zero callback */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_UNKNOWN, "probe-unknown");
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request req;
    request_init(&req, (probe_handle){0}, 1);
    probe_rc crc = G->gate_create(2, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t = 0;
    probe_rc brc = G->gate_begin(g, &req, &t);
    int ok = crc == PROBE_OK && brc == PROBE_EUNJUDGED && brc != PROBE_EDENIED &&
             e.effect_calls == 0 && G->gate_inflight(g) == 0 && file_size(eff_file) == 0;
    probe_check(&r, "G3_unknown_distinct_zero", ok,
                "begin=%s callbacks=%d inflight=%zu", probe_rc_str(brc),
                e.effect_calls, G->gate_inflight(g));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    remove(eff_file);
  }

  /* G4: missing/unavailable decider => fail closed */
  {
    probe_gate *g = NULL;
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request req;
    request_init(&req, (probe_handle){0}, 1);
    probe_rc crc = G->gate_create(2, &g);
    uint64_t t = 0;
    probe_rc brc = G->gate_begin(g, &req, &t);
    probe_rc cm = G->gate_commit(g, t, effect_cb, &e);
    int ok = crc == PROBE_OK && brc != PROBE_OK && brc != PROBE_OK &&
             e.effect_calls == 0 && cm != PROBE_OK && G->gate_inflight(g) == 0 &&
             file_size(eff_file) == 0;
    probe_check(&r, "G4_decider_unavailable_fail_closed", ok,
                "begin=%s commit=%s callbacks=%d inflight=%zu", probe_rc_str(brc),
                probe_rc_str(cm), e.effect_calls, G->gate_inflight(g));
    G->gate_destroy(g);
    remove(eff_file);
  }

  /* G5: quota exhaustion, no oversubscription */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    probe_request req;
    request_init(&req, (probe_handle){0}, 2);
    probe_rc crc = G->gate_create(2, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t1 = 0, t2 = 0;
    effect_ctx e = {0, 0, 0, NULL};
    probe_rc b1 = G->gate_begin(g, &req, &t1);
    probe_rc b2 = G->gate_begin(g, &req, &t2);
    size_t res = G->gate_reserved(g), avail = G->gate_available(g);
    probe_rc cm = G->gate_commit(g, t1, effect_cb, &e);
    probe_rc st = G->gate_settle(g, t1, cm);
    int ok = crc == PROBE_OK && b1 == PROBE_OK && t1 != 0 && b2 != PROBE_OK &&
             t2 == 0 && res == 2 && avail == 0 && res <= G->gate_quota(g) &&
             cm == PROBE_OK && e.effect_calls == 1;
    int after = st == PROBE_OK && G->gate_available(g) == 2 &&
                G->gate_inflight(g) == 0;
    ok = ok && after;
    probe_check(&r, "G5_quota_exhaustion", ok,
                "begin1=%s begin2=%s reserved=%zu available=%zu commit=%s callbacks=%d settle=%s",
                probe_rc_str(b1), probe_rc_str(b2), res, avail, probe_rc_str(cm),
                e.effect_calls, probe_rc_str(st));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
  }

  /* G6: check+occupancy same commit: quota=1, two concurrent ALLOW deciders */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    barrier_t bar;
    memset(&bar, 0, sizeof(bar));
    pthread_mutex_init(&bar.m, NULL);
    pthread_cond_init(&bar.cv, NULL);
    bar.target = 2;
    d.bar = &bar;
    d.barrier_ms = 800;
    probe_rc crc = G->gate_create(1, &g);
    G->gate_set_decider(g, decide_cb, &d);
    struct worker_arg { probe_gate *g; probe_request req; probe_rc rc; uint64_t ticket; } args[2];
    pthread_t th[2];
    for (int i = 0; i < 2; ++i) {
      request_init(&args[i].req, (probe_handle){0}, 1);
      args[i].g = g;
      args[i].rc = PROBE_EINTERNAL;
      args[i].ticket = 0;
    }
    void *(*worker)(void *) = NULL;
    /* nested function is non-standard; use file-scope worker below via static */
    (void)worker;
    /* Inline thread bodies via a static trampoline is declared after main. */
    extern void *g6_worker(void *arg);
    for (int i = 0; i < 2; ++i) pthread_create(&th[i], NULL, g6_worker, &args[i]);
    for (int i = 0; i < 2; ++i) pthread_join(th[i], NULL);
    int wins = (args[0].rc == PROBE_OK) + (args[1].rc == PROBE_OK);
    int losses_ok = 1;
    for (int i = 0; i < 2; ++i) {
      if (args[i].rc == PROBE_OK) continue;
      if (!probe_rc_is_failure_class(args[i].rc, PROBE_ECAPACITY)) losses_ok = 0;
    }
    size_t res = G->gate_reserved(g), q = G->gate_quota(g);
    int ok = crc == PROBE_OK && wins == 1 && losses_ok && res == 1 && res <= q &&
             bar.arrived == 2 && bar.timeouts == 0;
    probe_check(&r, "G6_check_and_reserve_atomic", ok,
                "wins=%d rcs=%s/%s reserved=%zu/%zu barrier_arrived=%d timeouts=%d",
                wins, probe_rc_str(args[0].rc), probe_rc_str(args[1].rc), res, q,
                bar.arrived, bar.timeouts);
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    pthread_mutex_destroy(&bar.m);
    pthread_cond_destroy(&bar.cv);
  }

  /* G7: callback runs without holding gate lock (helper begin must complete) */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    probe_rc crc = G->gate_create(4, &g);
    G->gate_set_decider(g, decide_cb, &d);
    struct nolock_ctx {
      probe_gate *g;
      pthread_mutex_t m;
      pthread_cond_t cv;
      int in_cb;
      int helper_done;
      int helper_ok;
      int timed_out;
      probe_rc helper_rc;
    } nc;
    memset(&nc, 0, sizeof(nc));
    pthread_mutex_init(&nc.m, NULL);
    pthread_cond_init(&nc.cv, NULL);
    nc.g = g;
    extern int g7_effect(void *ctx, uint64_t ticket, const probe_request *req);
    extern void *g7_helper(void *arg);
    probe_request req;
    request_init(&req, (probe_handle){0}, 1);
    uint64_t t = 0;
    probe_rc brc = G->gate_begin(g, &req, &t);
    pthread_t helper;
    pthread_create(&helper, NULL, g7_helper, &nc);
    probe_rc cm = G->gate_commit(g, t, g7_effect, &nc);
    pthread_join(helper, NULL);
    probe_rc st = G->gate_settle(g, t, cm);
    int ok = crc == PROBE_OK && brc == PROBE_OK && cm == PROBE_OK && st == PROBE_OK &&
             nc.helper_ok && !nc.timed_out && nc.helper_rc == PROBE_OK &&
             G->gate_inflight(g) == 0;
    probe_check(&r, "G7_no_lock_during_callback", ok,
                "commit=%s helper_ok=%d helper_rc=%s timed_out=%d inflight=%zu",
                probe_rc_str(cm), nc.helper_ok, probe_rc_str(nc.helper_rc),
                nc.timed_out, G->gate_inflight(g));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    pthread_mutex_destroy(&nc.m);
    pthread_cond_destroy(&nc.cv);
  }

  /* G8: ticket one-shot transitions */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    effect_ctx e = {0, 0, 0, NULL};
    probe_request req;
    request_init(&req, (probe_handle){0}, 1);
    probe_rc crc = G->gate_create(4, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t = 0, t2 = 0;
    probe_rc b1 = G->gate_begin(g, &req, &t);
    probe_rc cm1 = G->gate_commit(g, t, effect_cb, &e);
    probe_rc cm2 = G->gate_commit(g, t, effect_cb, &e);
    probe_rc ab1 = G->gate_abort(g, t);
    probe_rc st1 = G->gate_settle(g, t, cm1);
    probe_rc st2 = G->gate_settle(g, t, cm1);
    probe_rc b2 = G->gate_begin(g, &req, &t2);
    probe_rc ab2 = G->gate_abort(g, t2);
    probe_rc cm3 = G->gate_commit(g, t2, effect_cb, &e);
    int ok = crc == PROBE_OK && b1 == PROBE_OK && cm1 == PROBE_OK &&
             cm2 != PROBE_OK && ab1 != PROBE_OK && st1 == PROBE_OK &&
             st2 != PROBE_OK && b2 == PROBE_OK && ab2 == PROBE_OK &&
             cm3 != PROBE_OK && e.effect_calls == 1 && G->gate_inflight(g) == 0;
    probe_check(&r, "G8_ticket_single_use", ok,
                "commit1=%s commit2=%s abort_after_commit=%s settle1=%s settle2=%s abort_then_commit=%s callbacks=%d inflight=%zu",
                probe_rc_str(cm1), probe_rc_str(cm2), probe_rc_str(ab1),
                probe_rc_str(st1), probe_rc_str(st2), probe_rc_str(cm3),
                e.effect_calls, G->gate_inflight(g));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
  }

  /* G9: settle conservation incl. effect failure */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_ALLOW, "allow");
    effect_ctx e = {0, 0, 0, NULL};
    probe_request req;
    request_init(&req, (probe_handle){0}, 2);
    probe_rc crc = G->gate_create(3, &g);
    G->gate_set_decider(g, decide_cb, &d);
    int ok = crc == PROBE_OK;
    char detail[256] = "conservation ok";
    for (int i = 0; i < 5 && ok; ++i) {
      uint64_t t = 0;
      probe_rc b = G->gate_begin(g, &req, &t);
      probe_rc cm = G->gate_commit(g, t, effect_cb, &e);
      probe_rc st = G->gate_settle(g, t, cm);
      if (b != PROBE_OK || cm != PROBE_OK || st != PROBE_OK ||
          G->gate_inflight(g) != 0 || G->gate_available(g) != 3) {
        ok = 0;
        snprintf(detail, sizeof(detail), "iter=%d begin=%s commit=%s settle=%s inflight=%zu avail=%zu",
                 i, probe_rc_str(b), probe_rc_str(cm), probe_rc_str(st),
                 G->gate_inflight(g), G->gate_available(g));
      }
    }
    if (ok) {
      uint64_t t = 0;
      probe_request rq;
      request_init(&rq, (probe_handle){0}, 1);
      probe_rc b = G->gate_begin(g, &rq, &t);
      probe_rc cm = G->gate_commit(g, t, effect_fail_cb, &e);
      probe_rc st = G->gate_settle(g, t, cm);
      if (b != PROBE_OK || cm == PROBE_OK || st != PROBE_OK ||
          G->gate_inflight(g) != 0 || G->gate_available(g) != 3) {
        ok = 0;
        snprintf(detail, sizeof(detail), "effect-fail path: begin=%s commit=%s settle=%s inflight=%zu",
                 probe_rc_str(b), probe_rc_str(cm), probe_rc_str(st), G->gate_inflight(g));
      }
    }
    probe_check(&r, "G9_settle_conservation", ok, "%s", detail);
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
  }

  /* G10: reject before effect: external file remains untouched on reject */
  {
    probe_gate *g = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_DENY, "probe-deny");
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request rq;
    request_init(&rq, (probe_handle){0}, 1);
    remove(eff_file);
    probe_rc crc = G->gate_create(2, &g);
    G->gate_set_decider(g, decide_cb, &d);
    uint64_t t = 0;
    probe_rc b1 = G->gate_begin(g, &rq, &t);
    int denied_zero = crc == PROBE_OK && b1 != PROBE_OK && e.effect_calls == 0 && file_size(eff_file) == 0;
    d.dec = PROBE_DEC_ALLOW;
    uint64_t t2 = 0;
    probe_rc b2 = G->gate_begin(g, &rq, &t2);
    probe_rc cm = G->gate_commit(g, t2, effect_cb, &e);
    probe_rc st = G->gate_settle(g, t2, cm);
    int allow_one = b2 == PROBE_OK && cm == PROBE_OK && st == PROBE_OK &&
                    e.effect_calls == 1 && file_size(eff_file) == 1;
    probe_check(&r, "G10_reject_before_effect", denied_zero && allow_one,
                "deny begin=%s effect=%d file=%d; allow begin=%s callbacks=%d file=%d",
                probe_rc_str(b1), e.effect_calls, file_size(eff_file),
                probe_rc_str(b2), e.effect_calls, file_size(eff_file));
    G->gate_destroy(g);
    decide_ctx_destroy(&d);
    remove(eff_file);
  }

  /* G11: deny/unknown writes fault fact; allow does not */
  {
    probe_gate *g = NULL;
    probe_fault_store *fs = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_DENY, "probe-deny");
    probe_request rq;
    request_init(&rq, (probe_handle){0}, 1);
    probe_rc crc = G->gate_create(4, &g);
    probe_rc frc = F->fault_create(NULL, 8, &fs);
    G->gate_set_decider(g, decide_cb, &d);
    G->gate_set_fault_store(g, fs);
    uint64_t t = 0;
    probe_rc b1 = G->gate_begin(g, &rq, &t);
    size_t c1 = F->fault_count(fs);
    d.dec = PROBE_DEC_UNKNOWN;
    probe_rc b2 = G->gate_begin(g, &rq, &t);
    size_t c2 = F->fault_count(fs);
    probe_fault_record rec;
    memset(&rec, 0, sizeof(rec));
    probe_rc gr = F->fault_get(fs, 0, &rec);
    d.dec = PROBE_DEC_ALLOW;
    uint64_t t3 = 0;
    probe_rc b3 = G->gate_begin(g, &rq, &t3);
    size_t c3 = F->fault_count(fs);
    int ok = crc == PROBE_OK && frc == PROBE_OK && b1 == PROBE_EDENIED &&
             b2 == PROBE_EUNJUDGED && c1 == 1 && c2 == 2 && c3 == 2 &&
             gr == PROBE_OK && rec.effective == 0 && strcmp(rec.phase, "pre-effect") == 0 &&
             strcmp(rec.kind, "denied") == 0 && b3 == PROBE_OK;
    if (b3 == PROBE_OK) G->gate_abort(g, t3);
    probe_check(&r, "G11_fault_fact_linkage", ok,
                "deny=%s unknown=%s counts=1:%zu 2:%zu allow:%zu kind=%s phase=%s effective=%u",
                probe_rc_str(b1), probe_rc_str(b2), c1, c2, c3, rec.kind, rec.phase,
                rec.effective);
    G->gate_destroy(g);
    F->fault_destroy(fs);
    decide_ctx_destroy(&d);
  }

  /* G12: fault store full => fail closed, never allow/callback */
  {
    probe_gate *g = NULL;
    probe_fault_store *fs = NULL;
    decide_ctx d;
    decide_ctx_init(&d, PROBE_DEC_DENY, "probe-deny");
    effect_ctx e = {0, 0, 0, eff_file};
    probe_request rq;
    request_init(&rq, (probe_handle){0}, 1);
    remove(eff_file);
    probe_rc crc = G->gate_create(2, &g);
    probe_rc frc = F->fault_create(NULL, 2, &fs);
    for (int i = 0; i < 2; ++i) {
      probe_fault_record in;
      memset(&in, 0, sizeof(in));
      in.mode = PROBE_MODE_RESTRICTED;
      in.effective = 0;
      snprintf(in.kind, sizeof(in.kind), "seed");
      snprintf(in.phase, sizeof(in.phase), "pre-effect");
      snprintf(in.evidence, sizeof(in.evidence), "seed-%d", i);
      F->fault_emit(fs, &in, NULL);
    }
    size_t before = F->fault_count(fs);
    G->gate_set_decider(g, decide_cb, &d);
    G->gate_set_fault_store(g, fs);
    uint64_t t = 0;
    probe_rc b = G->gate_begin(g, &rq, &t);
    int callback = 0;
    if (b == PROBE_OK) {
      probe_rc cm = G->gate_commit(g, t, effect_cb, &e);
      G->gate_settle(g, t, cm);
      callback = e.effect_calls;
    }
    size_t after = F->fault_count(fs);
    size_t unrec = G->gate_unrecorded(g);
    int ok = crc == PROBE_OK && frc == PROBE_OK && before == 2 && after == 2 &&
             b != PROBE_OK && callback == 0 && file_size(eff_file) == 0 &&
             (b == PROBE_EFULL || unrec > 0) && G->gate_inflight(g) == 0;
    probe_check(&r, "G12_fault_full_fail_closed", ok,
                "begin=%s callbacks=%d unrecorded=%zu fault_count=%zu->%zu file=%d",
                probe_rc_str(b), callback, unrec, before, after, file_size(eff_file));
    G->gate_destroy(g);
    F->fault_destroy(fs);
    decide_ctx_destroy(&d);
    remove(eff_file);
  }

  return probe_run_finish(&r);
}

/* ---- thread helpers (file scope) ---- */

struct g6_arg {
  probe_gate *g;
  probe_request req;
  probe_rc rc;
  uint64_t ticket;
};

void *g6_worker(void *arg) {
  struct g6_arg *a = (struct g6_arg *)arg;
  const probe_api *api = probe_api_get();
  a->rc = api->gate.gate_begin(a->g, &a->req, &a->ticket);
  return NULL;
}

struct g7_arg {
  probe_gate *g;
  pthread_mutex_t m;
  pthread_cond_t cv;
  int in_cb;
  int helper_done;
  int helper_ok;
  int timed_out;
  probe_rc helper_rc;
};

int g7_effect(void *ctx, uint64_t ticket, const probe_request *req) {
  (void)ticket; (void)req;
  struct g7_arg *nc = (struct g7_arg *)ctx;
  pthread_mutex_lock(&nc->m);
  nc->in_cb = 1;
  pthread_cond_broadcast(&nc->cv);
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  ts.tv_sec += 2;
  while (!nc->helper_done) {
    if (pthread_cond_timedwait(&nc->cv, &nc->m, &ts) == ETIMEDOUT) {
      nc->timed_out = 1;
      break;
    }
  }
  pthread_mutex_unlock(&nc->m);
  return 0;
}

void *g7_helper(void *arg) {
  struct g7_arg *nc = (struct g7_arg *)arg;
  const probe_api *api = probe_api_get();
  pthread_mutex_lock(&nc->m);
  struct timespec wts;
  clock_gettime(CLOCK_REALTIME, &wts);
  wts.tv_sec += 2;
  while (!nc->in_cb) {
    if (pthread_cond_timedwait(&nc->cv, &nc->m, &wts) == ETIMEDOUT) break;
  }
  int saw_cb = nc->in_cb;
  pthread_mutex_unlock(&nc->m);
  if (!saw_cb) {
    pthread_mutex_lock(&nc->m);
    nc->helper_rc = PROBE_EFAULT;
    nc->helper_ok = 0;
    nc->helper_done = 1;
    pthread_cond_broadcast(&nc->cv);
    pthread_mutex_unlock(&nc->m);
    return NULL;
  }
  probe_request rq;
  memset(&rq, 0, sizeof(rq));
  rq.op = "helper.op";
  rq.mode = PROBE_MODE_RESTRICTED;
  rq.cost = 1;
  uint64_t t = 0;
  probe_rc rc = api->gate.gate_begin(nc->g, &rq, &t);
  if (rc == PROBE_OK) api->gate.gate_abort(nc->g, t);
  pthread_mutex_lock(&nc->m);
  nc->helper_rc = rc;
  nc->helper_ok = (rc == PROBE_OK);
  nc->helper_done = 1;
  pthread_cond_broadcast(&nc->cv);
  pthread_mutex_unlock(&nc->m);
  return NULL;
}

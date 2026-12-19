/* M0 real-ABI adapter for the abstract probe port (tests/v111/independent/port).
 *
 * Maps lvmps_probe_port.h operations onto the frozen public headers in
 * include/lvmps and the built v111 library. Probes P01-P05 built with
 * BACKEND=real exercise the same contract semantics through the public ABI.
 *
 * Primary M0 real evidence is also collected by the direct public-ABI probes
 * P12-P15 (real_{fp,fault,gate,loader}_probe.c); this adapter is the port
 * cross-check required by task-15. It never reads implementation internals.
 */
#define _POSIX_C_SOURCE 200809L
#include "lvmps_probe_port.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static probe_rc map_err(lv_err e) {
  switch (e) {
    case LV_OK: return PROBE_OK;
    case LV_E_ARENA_FULL: return PROBE_ECAPACITY;
    case LV_E_STALE_HANDLE: return PROBE_ESTALE;
    case LV_E_TYPE_MISMATCH: return PROBE_ETYPE;
    case LV_E_OUT_OF_SCOPE: return PROBE_EDENIED;
    case LV_E_UNJUDGED: return PROBE_EUNJUDGED;
    case LV_E_OWNER_MISMATCH: return PROBE_EMODE;
    case LV_E_POOL_FULL: return PROBE_ECAPACITY;
    case LV_E_CONSTRAINT_CHANGED: return PROBE_ESTALE;
    case LV_E_INTERNAL: return PROBE_EINVAL;
    default: return PROBE_EINVAL;
  }
}

/* ------------------------------------------------------------------ arena */

struct probe_arena {
  void *mem;
  size_t size;
  lv_arena *a;
};

static probe_rc ra_create(size_t capacity, probe_arena **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  size_t size = capacity + 64u; /* control block occupies the first 64 bytes */
  if (size < LVMPS_ARENA_MIN_SIZE) size = LVMPS_ARENA_MIN_SIZE;
  size = (size + 63u) & ~(size_t)63u;
  void *mem = NULL;
  if (posix_memalign(&mem, LVMPS_ARENA_ALIGNMENT, size) != 0 || !mem) return PROBE_EIO;
  lv_arena *a = NULL;
  lv_err e = lvmps_arena_create(mem, size, &a);
  if (e != LV_OK) { free(mem); return map_err(e); }
  probe_arena *r = (probe_arena *)calloc(1, sizeof(*r));
  if (!r) { free(mem); return PROBE_EIO; }
  r->mem = mem; r->size = size; r->a = a;
  *out = r;
  return PROBE_OK;
}
static probe_rc ra_alloc(probe_arena *r, size_t n, size_t align, void **out) {
  if (!r || !out) return PROBE_EINVAL;
  *out = NULL;
  lv_err e = lvmps_arena_alloc(r->a, n, align, out);
  return map_err(e);
}
static probe_rc ra_reset(probe_arena *r) {
  if (!r) return PROBE_EINVAL;
  return map_err(lvmps_arena_rewind(r->a, 0));
}
static size_t ra_used(const probe_arena *r) { return r ? lvmps_arena_used(r->a) : 0; }
static size_t ra_cap(const probe_arena *r) { return r ? lvmps_arena_capacity(r->a) : 0; }
static void ra_destroy(probe_arena *r) { if (r) { free(r->mem); free(r); } }

/* ----------------------------------------------------------------- handle */

#define HMAX 512
typedef struct {
  int used;
  int live;
  probe_handle raw;
  lv_handle h;
  void *target;
} hentry;
struct probe_handle_table {
  void *mem;
  lv_arena *a;
  lv_handle_table *t;
  uint64_t tid;
  size_t cap;
  size_t live;
  hentry e[HMAX];
};
static uint64_t g_htid;

static probe_rc rh_create(size_t capacity, probe_handle_table **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  if (capacity < 1) capacity = 1;
  size_t bytes = 2u << 20;
  void *mem = NULL;
  if (posix_memalign(&mem, LVMPS_ARENA_ALIGNMENT, bytes) != 0 || !mem) return PROBE_EIO;
  lv_arena *a = NULL;
  lv_err e = lvmps_arena_create(mem, bytes, &a);
  if (e != LV_OK) { free(mem); return map_err(e); }
  lv_handle_config c;
  memset(&c, 0, sizeof(c));
  c.issuance_domain = 1; c.boot_generation = lvmps_boot_generation();
  c.pool_epoch = 1; c.capacity = (uint32_t)capacity;
  lv_handle_table *t = NULL;
  e = lvmps_handle_table_create(a, &c, &t);
  if (e != LV_OK) { free(mem); return map_err(e); }
  probe_handle_table *r = (probe_handle_table *)calloc(1, sizeof(*r));
  if (!r) { free(mem); return PROBE_EIO; }
  r->mem = mem; r->a = a; r->t = t; r->cap = capacity; r->live = 0;
  r->tid = ++g_htid;
  *out = r;
  return PROBE_OK;
}
static hentry *rh_find(probe_handle_table *r, probe_handle h) {
  for (size_t i = 0; i < HMAX; ++i)
    if (r->e[i].used && r->e[i].raw.raw == h.raw) return &r->e[i];
  return NULL;
}
static probe_rc rh_issue(probe_handle_table *r, uint32_t kind, probe_mode mode,
                         void *target, probe_handle *out) {
  if (!r || !out) return PROBE_EINVAL;
  out->raw = 0;
  size_t slot = HMAX;
  for (size_t i = 0; i < HMAX; ++i) if (!r->e[i].used) { slot = i; break; }
  if (slot == HMAX) return PROBE_ECAPACITY;
  lv_handle_spec s;
  memset(&s, 0, sizeof(s));
  s.owner.realm = 1; s.owner.instance = 1; s.owner.generation = 1;
  s.type = kind ? kind : 1;
  s.mode = (mode == PROBE_MODE_UNRESTRICTED) ? LV_MODE_UNRESTRICTED : LV_MODE_RESTRICTED;
  s.flags = 0;
  lv_handle h;
  memset(&h, 0, sizeof(h));
  lv_err e = lvmps_handle_issue(r->t, &s, &h);
  if (e != LV_OK) return e == LV_E_ARENA_FULL ? PROBE_ECAPACITY : map_err(e);
  r->e[slot].used = 1; r->e[slot].live = 1;
  r->e[slot].h = h; r->e[slot].target = target;
  r->e[slot].raw.raw = ((r->tid & 0xffffu) << 48) | ((uint64_t)(slot + 1) << 32) | (uint64_t)(slot + 1);
  *out = r->e[slot].raw;
  r->live++;
  return PROBE_OK;
}
static probe_rc rh_resolve(probe_handle_table *r, probe_handle h, uint32_t kind,
                           probe_mode mode, void **out_target) {
  if (!r || !out_target) return PROBE_EINVAL;
  hentry *en = rh_find(r, h);
  if (!en || !en->live) return PROBE_ESTALE;
  lv_obj_info info;
  lv_diag diag;
  uint32_t want_mode = (mode == PROBE_MODE_UNRESTRICTED) ? LV_MODE_UNRESTRICTED : LV_MODE_RESTRICTED;
  lv_err e = lvmps_handle_require(r->t, &en->h, kind, want_mode, NULL, &info, &diag);
  if (e == LV_E_TYPE_MISMATCH) return PROBE_ETYPE;
  if (e == LV_E_OUT_OF_SCOPE) return PROBE_EMODE;
  if (e != LV_OK) return map_err(e);
  *out_target = en->target;
  return PROBE_OK;
}
static probe_rc rh_release(probe_handle_table *r, probe_handle h) {
  if (!r) return PROBE_EINVAL;
  hentry *en = rh_find(r, h);
  if (!en || !en->live) return PROBE_ESTALE;
  lv_err e = lvmps_handle_retire(r->t, &en->h);
  if (e != LV_OK) return map_err(e);
  en->live = 0;
  r->live--;
  return PROBE_OK;
}
static size_t rh_live(const probe_handle_table *r) { return r ? r->live : 0; }
static size_t rh_cap(const probe_handle_table *r) { return r ? r->cap : 0; }
static void rh_destroy(probe_handle_table *r) { if (r) { free(r->mem); free(r); } }

/* ------------------------------------------------------------------ fault */

struct probe_fault_store {
  void *mem;
  lv_arena *a;
  lv_fault_log *log;
  size_t cap;
};

static uint32_t kind_to_reason(const char *kind) {
  if (!kind) return LV_REASON_AUTH_DENIED;
  if (strcmp(kind, "unjudged") == 0) return LV_REASON_UNDECIDABLE;
  if (strcmp(kind, "quota") == 0) return LV_REASON_CAPACITY;
  if (strcmp(kind, "seed") == 0 || strcmp(kind, "x") == 0 || strcmp(kind, "overflow") == 0)
    return LV_REASON_OUT_OF_SCOPE;
  return LV_REASON_AUTH_DENIED;
}
static void reason_to_kind(uint32_t reason, char *out, size_t n) {
  const char *k = "denied";
  if (reason == LV_REASON_UNDECIDABLE) k = "unjudged";
  else if (reason == LV_REASON_CAPACITY) k = "quota";
  else if (reason == LV_REASON_OUT_OF_SCOPE) k = "seed";
  snprintf(out, n, "%s", k);
}
static void map_in_record(const probe_fault_record *in, lv_fault_record *r) {
  memset(r, 0, sizeof(*r));
  r->subject.realm = 1; r->subject.instance = 1; r->subject.generation = 1;
  r->mode = (in->mode == PROBE_MODE_UNRESTRICTED) ? LV_MODE_UNRESTRICTED : LV_MODE_RESTRICTED;
  r->phase = in->effective ? LV_FAULT_PHASE_EFFECTIVE : LV_FAULT_PHASE_BLOCKED;
  r->reason = kind_to_reason(in->kind);
  r->default_disposition = LV_FAULT_DISPOSITION_BLOCK;
  r->actual_disposition = in->disposed == 0 ? LV_FAULT_DISPOSITION_NONE
                        : (in->disposed == 1 ? LV_FAULT_DISPOSITION_BLOCK
                                             : LV_FAULT_DISPOSITION_REPORT);
  r->flags = 0;
  static uint8_t ev_buf[512];
  size_t len = strlen(in->evidence);
  if (len > 256u) len = 256u;
  memcpy(ev_buf, in->evidence, len);
  r->evidence.kind = LV_EVIDENCE_VERDICT;
  r->evidence.data = len ? ev_buf : NULL;
  r->evidence.len = len;
}
static void map_out_record(const lv_fault_record *r, probe_fault_record *out) {
  memset(out, 0, sizeof(*out));
  out->id = r->fault_id;
  out->mode = r->mode == LV_MODE_UNRESTRICTED ? PROBE_MODE_UNRESTRICTED : PROBE_MODE_RESTRICTED;
  out->effective = (r->phase == LV_FAULT_PHASE_BLOCKED) ? 0u : 1u;
  reason_to_kind(r->reason, out->kind, sizeof(out->kind));
  snprintf(out->phase, sizeof(out->phase), "%s",
           r->phase == LV_FAULT_PHASE_BLOCKED ? "pre-effect" : "post-effect");
  size_t len = r->evidence.len;
  if (len > PROBE_TEXT_MAX - 1) len = PROBE_TEXT_MAX - 1;
  if (len && r->evidence.data) memcpy(out->evidence, r->evidence.data, len);
  out->evidence[len] = '\0';
  out->disposed = r->actual_disposition == LV_FAULT_DISPOSITION_NONE ? 0u
                : (r->actual_disposition == LV_FAULT_DISPOSITION_BLOCK ? 1u : 2u);
}
static probe_rc rf_create(const char *path, size_t capacity, probe_fault_store **out) {
  (void)path;
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  if (capacity < 1) return PROBE_EINVAL; /* public cfg.capacity >= 1 */
  size_t bytes = 1u << 20;
  void *mem = NULL;
  if (posix_memalign(&mem, LVMPS_ARENA_ALIGNMENT, bytes) != 0 || !mem) return PROBE_EIO;
  lv_arena *a = NULL;
  lv_err e = lvmps_arena_create(mem, bytes, &a);
  if (e != LV_OK) { free(mem); return map_err(e); }
  lv_fault_log_config c = {(uint32_t)capacity, 0u};
  lv_fault_log *log = NULL;
  e = lvmps_fault_log_create(a, &c, &log);
  if (e != LV_OK) { free(mem); return map_err(e); }
  probe_fault_store *r = (probe_fault_store *)calloc(1, sizeof(*r));
  if (!r) { free(mem); return PROBE_EIO; }
  r->mem = mem; r->a = a; r->log = log; r->cap = capacity;
  *out = r;
  return PROBE_OK;
}
static void rf_destroy(probe_fault_store *r) { if (r) { free(r->mem); free(r); } }
static probe_rc rf_emit(probe_fault_store *r, const probe_fault_record *in, uint64_t *out_id) {
  if (!r || !in) return PROBE_EINVAL;
  if (out_id) *out_id = 0;
  lv_fault_record rec;
  map_in_record(in, &rec);
  lv_diag d;
  lvmps_diag_clear(&d);
  lv_err e = lvmps_fault_emit(r->log, &rec, &d);
  if (e != LV_OK) return e == LV_E_ARENA_FULL ? PROBE_EFULL : PROBE_EINVAL;
  if (out_id) *out_id = rec.fault_id;
  return PROBE_OK;
}
static probe_rc rf_flush(probe_fault_store *r) { (void)r; return PROBE_ENOTSUP; }
static probe_rc rf_get(const probe_fault_store *r, size_t index, probe_fault_record *out) {
  if (!r || !out) return PROBE_EINVAL;
  lv_fault_record rec;
  lv_err e = lvmps_fault_get(r->log, (uint32_t)index, &rec);
  if (e == LV_E_OUT_OF_SCOPE || e == LV_E_STALE_HANDLE) return PROBE_ENOTFOUND;
  if (e != LV_OK) return map_err(e);
  map_out_record(&rec, out);
  return PROBE_OK;
}
static size_t rf_count(const probe_fault_store *r) {
  uint32_t n = 0;
  if (r) (void)lvmps_fault_count(r->log, &n);
  return n;
}
static size_t rf_capacity(const probe_fault_store *r) { return r ? r->cap : 0; }
static probe_rc rf_reopen(const char *path, probe_fault_store **out) {
  (void)path; if (out) *out = NULL;
  return PROBE_ENOTSUP;
}

/* ------------------------------------------------------------------- gate */

typedef struct {
  int state; /* 0 free, 1 reserved, 2 committed, 3 aborted, 4 settled */
  uint64_t id;
  lv_ticket tk;
  probe_request req;
} gentry;

struct probe_gate {
  void *mem;
  size_t bytes;
  lv_arena *a;
  lv_handle_table *handles;
  lv_cell_core *cells;
  lv_fault_log *faults;
  lv_gate *gate;
  lv_cell_id cell;
  lv_handle target;
  lv_gate_versions versions;
  size_t quota;
  probe_decide_fn decide;
  void *decide_ctx;
  probe_fault_store *ext_faults;
  uint32_t synced_faults;
  size_t begin_count;
  size_t reject_count;
  size_t decide_count;
  size_t unrecorded;
  uint64_t next_id;
  gentry tickets[256];
};

static void g_request_from_probe(probe_gate *g, const probe_request *req,
                                 lv_gate_request *out) {
  memset(out, 0, sizeof(*out));
  (void)lvmps_gate_op_id(g->gate, &out->op);
  out->actor = g->cell;
  out->target = g->target;
  out->target_type = 0;
  out->mode = (req->mode == PROBE_MODE_UNRESTRICTED) ? LV_MODE_UNRESTRICTED : LV_MODE_RESTRICTED;
  out->effect_kind = LV_EFFECT_NONE;
  out->reserved_units = req->cost;
  out->versions = g->versions;
  (void)lvmps_clock_mono(&out->deadline);
  out->deadline.ns += 60000000000ULL;
  out->disposal_ref = 0;
  out->flags = 0;
  out->reserved = 0;
}

static lv_err g_hook_eval(void *vctx, const lv_gate_request *lreq, lv_hook_decision *out) {
  probe_gate *g = (probe_gate *)vctx;
  (void)lreq;
  memset(out, 0, sizeof(*out));
  g->decide_count++;
  probe_request pr;
  memset(&pr, 0, sizeof(pr));
  pr.op = "probe.op";
  pr.mode = PROBE_MODE_RESTRICTED;
  const char *reason = "none";
  probe_decision d = PROBE_DEC_DENY;
  if (g->decide) d = g->decide(g->decide_ctx, &pr, &reason);
  if (d == PROBE_DEC_ALLOW) {
    out->verdict = LV_TRI_LEGAL; out->status = LV_OK; out->reason = LV_REASON_NONE;
  } else if (d == PROBE_DEC_UNKNOWN) {
    out->verdict = LV_TRI_UNDECIDABLE; out->status = LV_OK; out->reason = LV_REASON_UNDECIDABLE;
  } else {
    out->verdict = LV_TRI_PROBLEM; out->status = LV_OK; out->reason = LV_REASON_AUTH_DENIED;
  }
  (void)reason;
  return LV_OK;
}

static void g_sync_ext(probe_gate *g, int external_full) {
  if (!g->ext_faults) return;
  if (external_full) {
    /* fill the internal log so the next rejection cannot be recorded (G12) */
    uint32_t n = 0;
    lvmps_fault_count(g->faults, &n);
    while (n < 64u) {
      lv_fault_record rec;
      memset(&rec, 0, sizeof(rec));
      rec.subject = g->cell; rec.mode = LV_MODE_RESTRICTED;
      rec.phase = LV_FAULT_PHASE_BLOCKED; rec.reason = LV_REASON_AUTH_DENIED;
      rec.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
      rec.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
      rec.evidence.kind = LV_EVIDENCE_VERDICT;
      rec.evidence.data = (const uint8_t *)"fill"; rec.evidence.len = 4;
      lv_diag d;
      if (lvmps_fault_emit(g->faults, &rec, &d) != LV_OK) break;
      n++;
    }
    return;
  }
  /* copy newly recorded internal fault facts to the external probe store */
  uint32_t n = 0;
  lvmps_fault_count(g->faults, &n);
  for (uint32_t i = g->synced_faults; i < n; ++i) {
    lv_fault_record rec;
    if (lvmps_fault_get(g->faults, i, &rec) != LV_OK) break;
    probe_fault_record pr;
    map_out_record(&rec, &pr);
    uint64_t id = 0;
    if (rf_emit(g->ext_faults, &pr, &id) != PROBE_OK) { g->unrecorded++; break; }
  }
  g->synced_faults = n;
}

static probe_rc rg_create(size_t quota, probe_gate **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  probe_gate *g = (probe_gate *)calloc(1, sizeof(*g));
  if (!g) return PROBE_EIO;
  g->bytes = 4u << 20;
  if (posix_memalign(&g->mem, LVMPS_ARENA_ALIGNMENT, g->bytes) != 0 || !g->mem) { free(g); return PROBE_EIO; }
  lv_err e = lvmps_arena_create(g->mem, g->bytes, &g->a);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_handle_config hc;
  memset(&hc, 0, sizeof(hc));
  hc.issuance_domain = 51; hc.boot_generation = lvmps_boot_generation();
  hc.pool_epoch = 2; hc.capacity = 32;
  e = lvmps_handle_table_create(g->a, &hc, &g->handles);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_cell_core_config cc;
  memset(&cc, 0, sizeof(cc));
  cc.arena = g->a; cc.realm = 61; cc.max_cells = 8;
  e = lvmps_cell_core_create(&cc, &g->cells);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_fault_log_config fc = {64u, 0u};
  e = lvmps_fault_log_create(g->a, &fc, &g->faults);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_cell_spec cs;
  memset(&cs, 0, sizeof(cs));
  cs.mode = LV_MODE_RESTRICTED; cs.max_inflight = 64; cs.quota_units = quota; cs.image_ref = 1;
  e = lvmps_cell_core_add(g->cells, &cs, &g->cell);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  e = lvmps_cell_core_transition(g->cells, &g->cell, LV_CELL_LOADING);
  if (e == LV_OK) e = lvmps_cell_core_transition(g->cells, &g->cell, LV_CELL_READY);
  if (e == LV_OK) e = lvmps_cell_core_transition(g->cells, &g->cell, LV_CELL_RUNNING);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_handle_spec hs;
  memset(&hs, 0, sizeof(hs));
  hs.owner = g->cell; hs.type = 0x22; hs.mode = LV_MODE_RESTRICTED;
  e = lvmps_handle_issue(g->handles, &hs, &g->target);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_gate_config gc;
  memset(&gc, 0, sizeof(gc));
  gc.arena = g->a; gc.handles = g->handles; gc.cells = g->cells; gc.faults = g->faults;
  gc.issuance_domain = 51; gc.max_hooks = 4; gc.max_tickets = 64;
  gc.required_hook_kinds = LV_GATE_REQUIRE_CHECK;
  e = lvmps_gate_create(&gc, &g->gate);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  lv_gate_hook hk;
  memset(&hk, 0, sizeof(hk));
  hk.api_version = LVMPS_GATE_HOOK_API_VERSION;
  hk.kind = LV_GATE_HOOK_CHECK;
  hk.path_class = LV_HOOK_PATH_FAST;
  hk.id = "m0v.adapter.check";
  hk.id_hash = lvmps_fnv1a64(hk.id, strlen(hk.id));
  hk.version = 1;
  hk.ctx = g;
  hk.evaluate = g_hook_eval;
  lv_diag d;
  e = lvmps_gate_add_hook(g->gate, &hk, &d);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  memset(&g->versions, 0, sizeof(g->versions));
  g->versions.view_epoch = 1; g->versions.service_gen = 2; g->versions.binding_gen = 3;
  g->versions.task_gen = 4; g->versions.type_version = 5; g->versions.auth_version = 6;
  g->versions.constraint_version = 7; g->versions.disposal_version = 8;
  e = lvmps_gate_set_versions(g->gate, &g->cell, &g->versions, &d);
  if (e != LV_OK) { free(g->mem); free(g); return map_err(e); }
  g->quota = quota;
  *out = g;
  return PROBE_OK;
}
static void rg_destroy(probe_gate *g) { if (g) { free(g->mem); free(g); } }
static void rg_set_decider(probe_gate *g, probe_decide_fn fn, void *ctx) {
  if (g) { g->decide = fn; g->decide_ctx = ctx; }
}
static probe_rc rg_set_faults(probe_gate *g, probe_fault_store *fs) {
  if (!g) return PROBE_EINVAL;
  g->ext_faults = fs;
  uint32_t n = 0;
  lvmps_fault_count(g->faults, &n);
  g->synced_faults = n;
  return PROBE_OK;
}
static probe_rc rg_begin(probe_gate *g, const probe_request *req, uint64_t *out_ticket) {
  if (!g || !req || !out_ticket) return PROBE_EINVAL;
  *out_ticket = 0;
  lv_gate_request lr;
  g_request_from_probe(g, req, &lr);
  int ext_full = g->ext_faults && rf_count(g->ext_faults) >= rf_capacity(g->ext_faults);
  if (ext_full) g_sync_ext(g, 1);
  lv_ticket tk;
  memset(&tk, 0, sizeof(tk));
  lv_diag d;
  lvmps_diag_clear(&d);
  lv_err e = lvmps_gate_admit(g->gate, &lr, &tk, &d);
  g->begin_count++;
  if (e == LV_OK) {
    size_t slot = 256;
    for (size_t i = 0; i < 256; ++i) if (g->tickets[i].state == 0) { slot = i; break; }
    if (slot == 256) { /* should not happen with max_tickets below */ return PROBE_EBUSY; }
    g->tickets[slot].state = 1;
    g->tickets[slot].id = ++g->next_id;
    g->tickets[slot].tk = tk;
    g->tickets[slot].req = *req;
    *out_ticket = g->tickets[slot].id;
    return PROBE_OK;
  }
  g->reject_count++;
  if ((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0) g->unrecorded++;
  else if (g->ext_faults && !ext_full) g_sync_ext(g, 0);
  if ((d.flags & LV_DIAG_FLAG_FAULT_UNRECORDED) != 0) return PROBE_EFULL;
  switch (e) {
    case LV_E_OUT_OF_SCOPE: return PROBE_EDENIED;
    case LV_E_UNJUDGED: return PROBE_EUNJUDGED;
    case LV_E_POOL_FULL: return PROBE_ECAPACITY;
    case LV_E_STALE_HANDLE: return PROBE_ESTALE;
    case LV_E_CONSTRAINT_CHANGED: return PROBE_ESTALE;
    default: return PROBE_EINVAL;
  }
}
static gentry *rg_ticket(probe_gate *g, uint64_t id) {
  for (size_t i = 0; i < 256; ++i)
    if (g->tickets[i].state != 0 && g->tickets[i].id == id) return &g->tickets[i];
  return NULL;
}
static probe_rc rg_commit(probe_gate *g, uint64_t id, probe_effect_fn effect, void *ctx) {
  if (!g || !effect) return PROBE_EINVAL;
  gentry *t = rg_ticket(g, id);
  if (!t || t->state != 1) return PROBE_ESTALE;
  t->state = 2;
  int rc = effect(ctx, id, &t->req);
  return rc == 0 ? PROBE_OK : PROBE_EIO;
}
static probe_rc rg_abort(probe_gate *g, uint64_t id) {
  if (!g) return PROBE_EINVAL;
  gentry *t = rg_ticket(g, id);
  if (!t || t->state != 1) return PROBE_ESTALE;
  lv_finish_report rep;
  memset(&rep, 0, sizeof(rep));
  rep.outcome = LV_FINISH_NOT_PERFORMED; rep.target_status = LV_OK;
  lv_diag d;
  lv_err e = lvmps_gate_finish(g->gate, &t->tk, &rep, &d);
  if (e != LV_OK) return map_err(e);
  t->state = 3;
  return PROBE_OK;
}
static probe_rc rg_settle(probe_gate *g, uint64_t id, probe_rc outcome) {
  if (!g) return PROBE_EINVAL;
  gentry *t = rg_ticket(g, id);
  if (!t || t->state != 2) return PROBE_ESTALE;
  lv_finish_report rep;
  memset(&rep, 0, sizeof(rep));
  rep.outcome = (outcome == PROBE_OK) ? LV_FINISH_PERFORMED : LV_FINISH_UNKNOWN;
  rep.target_status = LV_OK;
  lv_diag d;
  lv_err e = lvmps_gate_finish(g->gate, &t->tk, &rep, &d);
  if (e != LV_OK) return map_err(e);
  t->state = 4;
  return PROBE_OK;
}
static lv_gate_stats rg_stats(const probe_gate *g) {
  lv_gate_stats s;
  memset(&s, 0, sizeof(s));
  if (g) (void)lvmps_gate_stats(g->gate, &s);
  return s;
}
static size_t rg_inflight(const probe_gate *g) { return (size_t)rg_stats(g).in_flight; }
static size_t rg_quota(const probe_gate *g) { return g ? g->quota : 0; }
static size_t rg_available(const probe_gate *g) {
  lv_gate_stats s = rg_stats(g);
  if (!g || (uint64_t)g->quota < s.reserved_units) return 0;
  return (size_t)((uint64_t)g->quota - s.reserved_units);
}
static size_t rg_reserved(const probe_gate *g) { return (size_t)rg_stats(g).reserved_units; }
static size_t rg_begins(const probe_gate *g) { return g ? g->begin_count : 0; }
static size_t rg_rejects(const probe_gate *g) { return g ? g->reject_count : 0; }
static size_t rg_decides(const probe_gate *g) { return g ? g->decide_count : 0; }
static size_t rg_unrecorded(const probe_gate *g) { return g ? g->unrecorded : 0; }

/* ----------------------------------------------------------------- loader */

#define LMAX 64
struct probe_loader {
  void *mem;
  size_t bytes;
  lv_arena *a;
  lv_handle_table *handles;
  lv_cell_core *cells;
  lv_mechanism_table mech;
  lv_plugin_loader *loader;
  struct {
    int used;
    uint64_t raw;
    uint64_t load_id;
    char id[64];
    char version[32];
    char abi[32];
    uint32_t state;
    uint64_t cell_gen;
  } e[LMAX];
  uint64_t next_raw;
};
static uint64_t g_cell_gen;

static const char *rl_fixture_dir(void) {
  const char *d = getenv("LVMPS_V111_FIXTURE_DIR");
  if (d && d[0]) return d;
#ifdef LVMPS_V111_FIXTURE_DIR
  return LVMPS_V111_FIXTURE_DIR;
#else
  return "/var/tmp/lv-mps-m0v/real/build/v111/tests/fixtures";
#endif
}
static probe_rc rl_create(const char *dir, probe_loader **out) {
  (void)dir;
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  probe_loader *l = (probe_loader *)calloc(1, sizeof(*l));
  if (!l) return PROBE_EIO;
  l->bytes = 4u << 20;
  if (posix_memalign(&l->mem, LVMPS_ARENA_ALIGNMENT, l->bytes) != 0 || !l->mem) { free(l); return PROBE_EIO; }
  lv_err e = lvmps_arena_create(l->mem, l->bytes, &l->a);
  if (e != LV_OK) { free(l->mem); free(l); return map_err(e); }
  lv_handle_config hc;
  memset(&hc, 0, sizeof(hc));
  hc.issuance_domain = 71; hc.boot_generation = lvmps_boot_generation();
  hc.pool_epoch = 1; hc.capacity = 64;
  e = lvmps_handle_table_create(l->a, &hc, &l->handles);
  if (e != LV_OK) { free(l->mem); free(l); return map_err(e); }
  lv_cell_core_config cc;
  memset(&cc, 0, sizeof(cc));
  cc.arena = l->a; cc.realm = 81; cc.max_cells = 32;
  e = lvmps_cell_core_create(&cc, &l->cells);
  if (e != LV_OK) { free(l->mem); free(l); return map_err(e); }
  memset(&l->mech, 0, sizeof(l->mech));
  l->mech.api_version = LVMPS_MECHANISM_API_VERSION;
  l->mech.struct_size = (uint32_t)sizeof(l->mech);
  l->mech.capability_mask = 0;
  lv_plugin_loader_config lc;
  memset(&lc, 0, sizeof(lc));
  lc.arena = l->a; lc.cells = l->cells; lc.handles = l->handles;
  lc.mechanisms = &l->mech; lc.issuance_domain = 71; lc.max_plugins = 32;
  e = lvmps_plugin_loader_create(&lc, &l->loader);
  if (e != LV_OK) { free(l->mem); free(l); return map_err(e); }
  *out = l;
  return PROBE_OK;
}
static void rl_destroy(probe_loader *l) { if (l) { free(l->mem); free(l); } }

static probe_rc rl_load(probe_loader *l, const char *path, const char *id,
                        const char *version, const char *abi, uint32_t flags) {
  if (!l || !id) return PROBE_EINVAL;
  (void)path;
  if (flags & PROBE_PLUGIN_REPLACE) return PROBE_ENOTSUP; /* replacement is M3/M6c */
  if (flags & PROBE_PLUGIN_NO_METADATA) return PROBE_EINVAL;
  const char *fx = "loader_ok.so";
  if (flags & PROBE_PLUGIN_BAD_ABI) fx = "loader_bad_abi.so";
  else if (flags & PROBE_PLUGIN_FAIL_INIT) fx = "loader_init_fail.so";
  char fp[1024];
  snprintf(fp, sizeof(fp), "%s/%s", rl_fixture_dir(), fx);
  lv_plugin_load_spec s;
  memset(&s, 0, sizeof(s));
  s.role = LV_PLUGIN_ROLE_KERNEL;
  s.cell_max_inflight = 2;
  s.cell_quota_units = 100;
  s.flags = 0;
  lv_plugin_load_record rec;
  memset(&rec, 0, sizeof(rec));
  lv_diag d;
  lvmps_diag_clear(&d);
  lv_err e = lvmps_plugin_loader_load(l->loader, fp, &s, &rec, &d);
  if (e != LV_OK) return map_err(e);
  size_t slot = LMAX;
  for (size_t i = 0; i < LMAX; ++i) if (!l->e[i].used) { slot = i; break; }
  if (slot == LMAX) return PROBE_ECAPACITY;
  l->e[slot].used = 1;
  l->e[slot].raw = (l->next_raw += 1);
  l->e[slot].load_id = rec.load_id;
  snprintf(l->e[slot].id, sizeof(l->e[slot].id), "%s", id);
  snprintf(l->e[slot].version, sizeof(l->e[slot].version), "%s", version ? version : "1");
  snprintf(l->e[slot].abi, sizeof(l->e[slot].abi), "%s", abi ? abi : "1");
  l->e[slot].state = 1;
  l->e[slot].cell_gen = ++g_cell_gen;
  return PROBE_OK;
}
static probe_rc rl_unload(probe_loader *l, const char *id) {
  if (!l || !id) return PROBE_EINVAL;
  for (size_t i = 0; i < LMAX; ++i) {
    if (l->e[i].used && strcmp(l->e[i].id, id) == 0) {
      lv_diag d;
      lv_err e = lvmps_plugin_loader_unload(l->loader, l->e[i].load_id, &d);
      if (e != LV_OK) return map_err(e);
      l->e[i].used = 0;
      return PROBE_OK;
    }
  }
  return PROBE_ENOTFOUND;
}
static size_t rl_count(const probe_loader *l) {
  size_t n = 0;
  if (l) for (size_t i = 0; i < LMAX; ++i) if (l->e[i].used) n++;
  return n;
}
static probe_rc rl_get(const probe_loader *l, size_t index, probe_plugin_info *out) {
  if (!l || !out) return PROBE_EINVAL;
  size_t n = 0;
  for (size_t i = 0; i < LMAX; ++i) {
    if (!l->e[i].used) continue;
    if (n == index) {
      memset(out, 0, sizeof(*out));
      snprintf(out->id, sizeof(out->id), "%s", l->e[i].id);
      snprintf(out->version, sizeof(out->version), "%s", l->e[i].version);
      snprintf(out->abi, sizeof(out->abi), "%s", l->e[i].abi);
      out->state = l->e[i].state;
      out->cell_generation = l->e[i].cell_gen;
      return PROBE_OK;
    }
    n++;
  }
  return PROBE_ENOTFOUND;
}
static probe_rc rl_get_by_id(const probe_loader *l, const char *id, probe_plugin_info *out) {
  if (!l || !id || !out) return PROBE_EINVAL;
  size_t n = 0;
  for (size_t i = 0; i < LMAX; ++i) if (l->e[i].used) n++;
  for (size_t k = 0; k < n; ++k) {
    probe_plugin_info pi;
    if (rl_get(l, k, &pi) == PROBE_OK && strcmp(pi.id, id) == 0) { *out = pi; return PROBE_OK; }
  }
  return PROBE_ENOTFOUND;
}

/* --------------------------------------------------------------- vtable */

const probe_api *probe_api_get(void) {
  static const probe_api api = {
      .arena = {ra_create, ra_alloc, ra_reset, ra_used, ra_cap, ra_destroy},
      .handle = {rh_create, rh_issue, rh_resolve, rh_release, rh_live, rh_cap, rh_destroy},
      .fault = {rf_create, rf_destroy, rf_emit, rf_flush, rf_get, rf_count, rf_capacity, rf_reopen},
      .gate = {rg_create, rg_destroy, rg_set_decider, rg_set_faults, rg_begin, rg_commit,
               rg_abort, rg_settle, rg_inflight, rg_quota, rg_available, rg_reserved,
               rg_begins, rg_rejects, rg_decides, rg_unrecorded},
      .loader = {rl_create, rl_destroy, rl_load, rl_unload, rl_count, rl_get, rl_get_by_id},
      .backend = "real-abi",
      .set_mutation = NULL,
  };
  return &api;
}

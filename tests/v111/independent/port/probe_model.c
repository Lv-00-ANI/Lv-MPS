/*
 * INDEPENDENT REFERENCE MODEL for M0 probe self-test and mutation controls.
 *
 * This file is NOT an implementation of lv-MPS and never provides acceptance
 * evidence. It implements the semantic port in lvmps_probe_port.h with a
 * straightforward, isolated model plus named single-point mutations. A probe
 * must (a) pass against the unmutated model and (b) fail against each of its
 * relevant mutations; a model pass is recorded as backend=model-selftest.
 */
#define _POSIX_C_SOURCE 200809L
#include "lvmps_probe_port.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_mutation[64];

static int mut_is(const char *name) {
  return g_mutation[0] != '\0' && strcmp(g_mutation, name) == 0;
}

static probe_rc set_mutation(const char *name) {
  static const char *const allowed[] = {
      "arena_heap_fallback", "arena_reset_leak", "arena_overlap",
      "arena_capacity_over", "handle_aba", "handle_stale_access",
      "handle_mode_ignore", "handle_kind_ignore", "handle_capacity_over",
      "handle_cross_table", "gate_deny_callback", "gate_unknown_allow",
      "gate_double_reserve", "gate_lock_in_callback", "gate_ticket_reuse",
      "gate_settle_leak", "gate_fault_missing", "gate_fault_full_allow",
      "gate_no_callback", "fault_full_overwrite", "fault_reopen_lose",
      "fault_shared_state", "loader_fail_no_cleanup", "loader_abi_ignore",
      "loader_meta_ignore", "loader_dup_overwrite",
      "loader_failed_replace_drops_old", "loader_list_drop",
  };
  for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); ++i) {
    if (strcmp(allowed[i], name) == 0) {
      snprintf(g_mutation, sizeof(g_mutation), "%s", name);
      return PROBE_OK;
    }
  }
  return PROBE_EINVAL;
}

/* ------------------------------------------------------------------ arena */

struct probe_arena {
  unsigned char *buf;
  void *raw;
  size_t cap;
  size_t used;
  size_t slack;
};

static size_t align_up(size_t v, size_t a) {
  if (a <= 1) return v;
  return (v + a - 1) & ~(a - 1);
}

static probe_rc m_arena_create(size_t capacity, probe_arena **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  probe_arena *a = (probe_arena *)calloc(1, sizeof(*a));
  if (!a) return PROBE_EIO;
  a->cap = capacity;
  a->slack = 65536;
  size_t bytes = capacity + a->slack;
  if (bytes < 64) bytes = 64;
  bytes = (bytes + 63u) & ~(size_t)63u;
  if (posix_memalign(&a->raw, 64, bytes) != 0) { free(a); return PROBE_EIO; }
  memset(a->raw, 0, bytes);
  a->buf = (unsigned char *)a->raw;
  *out = a;
  return PROBE_OK;
}

static probe_rc m_arena_alloc(probe_arena *a, size_t size, size_t align,
                              void **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  if (!a) return PROBE_EINVAL;
  if (align == 0 || (align & (align - 1)) != 0) return PROBE_EINVAL;
  size_t off = align_up(a->used, align);
  if (size == 0) return PROBE_EINVAL;
  if (size > (size_t)-1 - off) return PROBE_ECAPACITY;
  size_t end = off + size;
  size_t limit = a->cap;
  if (mut_is("arena_heap_fallback")) limit = a->cap + a->slack;
  if (end > limit) return PROBE_ECAPACITY;
  if (size > a->cap + a->slack || off > a->cap + a->slack) return PROBE_ECAPACITY;
  *out = a->buf + off;
  if (!mut_is("arena_overlap")) a->used = end;
  return PROBE_OK;
}

static probe_rc m_arena_reset(probe_arena *a) {
  if (!a) return PROBE_EINVAL;
  if (!mut_is("arena_reset_leak")) a->used = 0;
  return PROBE_OK;
}

static size_t m_arena_used(const probe_arena *a) { return a ? a->used : 0; }

static size_t m_arena_capacity(const probe_arena *a) {
  if (!a) return 0;
  if (mut_is("arena_capacity_over")) return a->cap + 1;
  return a->cap;
}

static void m_arena_destroy(probe_arena *a) {
  if (!a) return;
  free(a->raw);
  free(a);
}

/* ----------------------------------------------------------------- handle */

struct probe_handle_table {
  size_t cap;
  size_t cap_alloc;
  uint64_t table_id;
  struct {
    uint64_t gen;
    uint32_t kind;
    probe_mode mode;
    void *target;
    int live;
  } *slots;
};

static uint64_t g_table_counter;

static probe_rc m_handle_table_create(size_t capacity, probe_handle_table **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  probe_handle_table *t = (probe_handle_table *)calloc(1, sizeof(*t));
  if (!t) return PROBE_EIO;
  t->cap = capacity;
  t->cap_alloc = capacity + (mut_is("handle_capacity_over") ? 8 : 0);
  if (t->cap_alloc == 0) t->cap_alloc = 1;
  t->slots = calloc(t->cap_alloc, sizeof(*t->slots));
  if (!t->slots) { free(t); return PROBE_EIO; }
  t->table_id = ++g_table_counter;
  *out = t;
  return PROBE_OK;
}

static uint64_t make_token(uint64_t table_id, size_t slot, uint64_t gen) {
  if (mut_is("handle_aba")) gen = 1;
  return (table_id << 48) | ((uint64_t)(slot + 1) << 32) | (gen & 0xffffffffu);
}

static probe_rc m_handle_create(probe_handle_table *t, uint32_t kind,
                                probe_mode mode, void *target,
                                probe_handle *out) {
  if (!t || !out) return PROBE_EINVAL;
  out->raw = 0;
  if (mode != PROBE_MODE_RESTRICTED && mode != PROBE_MODE_UNRESTRICTED)
    return PROBE_EINVAL;
  size_t live = 0;
  size_t free_slot = (size_t)-1;
  for (size_t i = 0; i < t->cap_alloc; ++i) {
    if (t->slots[i].live) ++live;
    else if (free_slot == (size_t)-1) free_slot = i;
  }
  size_t limit = mut_is("handle_capacity_over") ? t->cap_alloc : t->cap;
  if (live >= limit || free_slot == (size_t)-1) return PROBE_ECAPACITY;
  if (!mut_is("handle_capacity_over") && free_slot >= t->cap) return PROBE_ECAPACITY;
  t->slots[free_slot].gen += 1;
  t->slots[free_slot].kind = kind;
  t->slots[free_slot].mode = mode;
  t->slots[free_slot].target = target;
  t->slots[free_slot].live = 1;
  out->raw = make_token(t->table_id, free_slot, t->slots[free_slot].gen);
  return PROBE_OK;
}

static probe_rc m_handle_resolve(probe_handle_table *t, probe_handle h,
                                 uint32_t expect_kind, probe_mode expect_mode,
                                 void **out_target) {
  if (!t || !out_target) return PROBE_EINVAL;
  if (h.raw == 0) return PROBE_ESTALE;
  uint64_t tid = (h.raw >> 48) & 0xffffu;
  size_t slot = (size_t)(((h.raw >> 32) & 0xffffu) - 1);
  uint64_t gen = h.raw & 0xffffffffu;
  if (mut_is("handle_cross_table")) {
    /* ignore table identity; match by slot/gen only */
  } else if (tid != (t->table_id & 0xffffu)) {
    return PROBE_ESTALE;
  }
  if (slot >= t->cap_alloc) return PROBE_ESTALE;
  if (gen == 0 || gen != t->slots[slot].gen) return PROBE_ESTALE;
  if (!mut_is("handle_stale_access") && !t->slots[slot].live) return PROBE_ESTALE;
  if (!t->slots[slot].live) {
    /* stale_access mutation: pretend the released slot still resolves */
    *out_target = t->slots[slot].target;
    return PROBE_OK;
  }
  if (!mut_is("handle_kind_ignore") && t->slots[slot].kind != expect_kind)
    return PROBE_ETYPE;
  if (!mut_is("handle_mode_ignore") && t->slots[slot].mode != expect_mode)
    return PROBE_EMODE;
  *out_target = t->slots[slot].target;
  return PROBE_OK;
}

static probe_rc m_handle_release(probe_handle_table *t, probe_handle h) {
  if (!t) return PROBE_EINVAL;
  if (h.raw == 0) return PROBE_ESTALE;
  uint64_t tid = (h.raw >> 48) & 0xffffu;
  size_t slot = (size_t)(((h.raw >> 32) & 0xffffu) - 1);
  uint64_t gen = h.raw & 0xffffffffu;
  if (tid != (t->table_id & 0xffffu)) return PROBE_ESTALE;
  if (slot >= t->cap_alloc) return PROBE_ESTALE;
  if (!t->slots[slot].live || gen != t->slots[slot].gen) return PROBE_ESTALE;
  t->slots[slot].live = 0;
  return PROBE_OK;
}

static size_t m_handle_live_count(const probe_handle_table *t) {
  if (!t) return 0;
  size_t n = 0;
  for (size_t i = 0; i < t->cap_alloc; ++i) if (t->slots[i].live) ++n;
  return n;
}

static size_t m_handle_capacity(const probe_handle_table *t) {
  return t ? t->cap : 0;
}

static void m_handle_table_destroy(probe_handle_table *t) {
  if (!t) return;
  free(t->slots);
  free(t);
}

/* ------------------------------------------------------------------ fault */

struct probe_fault_store {
  probe_fault_record *recs;
  size_t cap;
  size_t count;
  uint64_t next_id;
  char *path;
};

static probe_fault_store g_shared_store;
static probe_fault_record g_shared_recs[64];
static size_t g_shared_cap;
static size_t g_shared_count;
static uint64_t g_shared_next;

static probe_fault_store *fault_shared(void) {
  memset(&g_shared_store, 0, sizeof(g_shared_store));
  g_shared_store.recs = g_shared_recs;
  g_shared_store.cap = g_shared_cap ? g_shared_cap : 64;
  g_shared_store.count = g_shared_count;
  g_shared_store.next_id = g_shared_next;
  return &g_shared_store;
}

static probe_rc m_fault_create(const char *path, size_t capacity,
                               probe_fault_store **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  if (mut_is("fault_shared_state")) {
    g_shared_cap = capacity;
    g_shared_count = 0;
    g_shared_next = 0;
    *out = fault_shared();
    return PROBE_OK;
  }
  probe_fault_store *fs = (probe_fault_store *)calloc(1, sizeof(*fs));
  if (!fs) return PROBE_EIO;
  fs->cap = capacity;
  if (capacity > 0) {
    fs->recs = (probe_fault_record *)calloc(capacity, sizeof(*fs->recs));
    if (!fs->recs) { free(fs); return PROBE_EIO; }
  }
  if (path) {
    fs->path = strdup(path);
    if (!fs->path) { free(fs->recs); free(fs); return PROBE_EIO; }
  }
  *out = fs;
  return PROBE_OK;
}

static void m_fault_destroy(probe_fault_store *fs) {
  if (!fs || mut_is("fault_shared_state")) return;
  if (mut_is("fault_shared_state") == 0 && fs == &g_shared_store) return;
  free(fs->recs);
  free(fs->path);
  free(fs);
}

static probe_rc m_fault_emit(probe_fault_store *fs, const probe_fault_record *in,
                             uint64_t *out_id) {
  if (!fs || !in) return PROBE_EINVAL;
  if (out_id) *out_id = 0;
  if (fs->count >= fs->cap) {
    if (!mut_is("fault_full_overwrite") || fs->cap == 0) return PROBE_EFULL;
    /* mutation: overwrite oldest */
    uint64_t old_id = fs->recs[0].id;
    fs->recs[0] = *in;
    fs->recs[0].id = old_id;
    if (out_id) *out_id = old_id;
    if (mut_is("fault_shared_state")) g_shared_count = fs->count;
    return PROBE_OK;
  }
  probe_fault_record *r = &fs->recs[fs->count];
  memset(r, 0, sizeof(*r));
  r->id = ++fs->next_id;
  r->mode = in->mode;
  r->effective = in->effective;
  r->disposed = in->disposed;
  snprintf(r->kind, sizeof(r->kind), "%s", in->kind);
  snprintf(r->phase, sizeof(r->phase), "%s", in->phase);
  snprintf(r->evidence, sizeof(r->evidence), "%s", in->evidence);
  fs->count++;
  if (out_id) *out_id = r->id;
  if (mut_is("fault_shared_state")) g_shared_count = fs->count;
  return PROBE_OK;
}

static probe_rc write_u64(FILE *f, uint64_t v) {
  return fwrite(&v, sizeof(v), 1, f) == 1 ? PROBE_OK : PROBE_EIO;
}
static probe_rc read_u64(FILE *f, uint64_t *v) {
  return fread(v, sizeof(*v), 1, f) == 1 ? PROBE_OK : PROBE_EIO;
}

static probe_rc m_fault_flush(probe_fault_store *fs) {
  if (!fs) return PROBE_EINVAL;
  if (!fs->path) return PROBE_OK;
  FILE *f = fopen(fs->path, "wb");
  if (!f) return PROBE_EIO;
  const uint64_t magic = 0x4d30464c543031ULL; /* "M0FLT01" */
  uint64_t cnt = mut_is("fault_reopen_lose") ? 0 : fs->count;
  probe_rc rc = write_u64(f, magic);
  if (rc == PROBE_OK) rc = write_u64(f, (uint64_t)fs->cap);
  if (rc == PROBE_OK) rc = write_u64(f, cnt);
  for (size_t i = 0; rc == PROBE_OK && i < cnt; ++i) {
    const probe_fault_record *r = &fs->recs[i];
    rc = write_u64(f, r->id);
    uint64_t mode = r->mode, eff = r->effective, disp = r->disposed;
    if (rc == PROBE_OK) rc = write_u64(f, mode);
    if (rc == PROBE_OK) rc = write_u64(f, eff);
    if (rc == PROBE_OK) rc = write_u64(f, disp);
    if (rc == PROBE_OK && fwrite(r->kind, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
    if (rc == PROBE_OK && fwrite(r->phase, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
    if (rc == PROBE_OK && fwrite(r->evidence, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
  }
  if (fclose(f) != 0 && rc == PROBE_OK) rc = PROBE_EIO;
  return rc;
}

static probe_rc m_fault_reopen(const char *path, probe_fault_store **out) {
  if (!path || !out) return PROBE_EINVAL;
  *out = NULL;
  FILE *f = fopen(path, "rb");
  if (!f) return PROBE_ENOTFOUND;
  uint64_t magic = 0, cap = 0, cnt = 0;
  probe_rc rc = read_u64(f, &magic);
  if (rc == PROBE_OK) rc = read_u64(f, &cap);
  if (rc == PROBE_OK) rc = read_u64(f, &cnt);
  if (rc != PROBE_OK || magic != 0x4d30464c543031ULL || cnt > 4096) {
    fclose(f);
    return PROBE_EIO;
  }
  probe_fault_store *fs = (probe_fault_store *)calloc(1, sizeof(*fs));
  if (!fs) { fclose(f); return PROBE_EIO; }
  fs->cap = (size_t)cap;
  fs->recs = (probe_fault_record *)calloc(fs->cap ? fs->cap : 1, sizeof(*fs->recs));
  fs->path = strdup(path);
  if (!fs->recs || !fs->path) { fclose(f); free(fs->recs); free(fs->path); free(fs); return PROBE_EIO; }
  for (size_t i = 0; i < (size_t)cnt; ++i) {
    probe_fault_record *r = &fs->recs[i];
    uint64_t id = 0, mode = 0, eff = 0, disp = 0;
    rc = read_u64(f, &id);
    if (rc == PROBE_OK) rc = read_u64(f, &mode);
    if (rc == PROBE_OK) rc = read_u64(f, &eff);
    if (rc == PROBE_OK) rc = read_u64(f, &disp);
    if (rc == PROBE_OK && fread(r->kind, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
    if (rc == PROBE_OK && fread(r->phase, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
    if (rc == PROBE_OK && fread(r->evidence, 1, PROBE_TEXT_MAX, f) != PROBE_TEXT_MAX) rc = PROBE_EIO;
    if (rc != PROBE_OK) break;
    r->id = id;
    r->mode = (uint32_t)mode;
    r->effective = (uint32_t)eff;
    r->disposed = (uint32_t)disp;
    r->kind[PROBE_TEXT_MAX - 1] = '\0';
    r->phase[PROBE_TEXT_MAX - 1] = '\0';
    r->evidence[PROBE_TEXT_MAX - 1] = '\0';
    if (id > fs->next_id) fs->next_id = id;
  }
  fclose(f);
  if (rc != PROBE_OK) { free(fs->recs); free(fs->path); free(fs); return PROBE_EIO; }
  fs->count = (size_t)cnt;
  if (mut_is("fault_reopen_lose")) fs->count = 0;
  *out = fs;
  return PROBE_OK;
}

static probe_rc m_fault_get(const probe_fault_store *fs, size_t index,
                            probe_fault_record *out) {
  if (!fs || !out) return PROBE_EINVAL;
  if (index >= fs->count) return PROBE_ENOTFOUND;
  *out = fs->recs[index];
  return PROBE_OK;
}

static size_t m_fault_count(const probe_fault_store *fs) {
  return fs ? fs->count : 0;
}

static size_t m_fault_capacity(const probe_fault_store *fs) {
  return fs ? fs->cap : 0;
}

/* ------------------------------------------------------------------- gate */

typedef struct {
  uint64_t id;
  int state; /* 0 free, 1 reserved, 2 committed, 3 aborted, 4 settled */
  uint32_t cost;
  probe_request req;
} gate_ticket;

struct probe_gate {
  pthread_mutex_t lock;
  size_t quota;
  long long reserved;
  probe_decide_fn decide;
  void *decide_ctx;
  probe_fault_store *faults;
  gate_ticket tickets[256];
  uint64_t next_ticket;
  size_t begin_count;
  size_t reject_count;
  size_t decide_count;
  size_t unrecorded;
};

static probe_rc m_gate_create(size_t quota, probe_gate **out) {
  if (!out) return PROBE_EINVAL;
  *out = NULL;
  probe_gate *g = (probe_gate *)calloc(1, sizeof(*g));
  if (!g) return PROBE_EIO;
  pthread_mutex_init(&g->lock, NULL);
  g->quota = quota;
  *out = g;
  return PROBE_OK;
}

static void m_gate_destroy(probe_gate *g) {
  if (!g) return;
  pthread_mutex_destroy(&g->lock);
  free(g);
}

static void m_gate_set_decider(probe_gate *g, probe_decide_fn fn, void *ctx) {
  if (!g) return;
  g->decide = fn;
  g->decide_ctx = ctx;
}

static probe_rc m_gate_set_fault_store(probe_gate *g, probe_fault_store *fs) {
  if (!g) return PROBE_EINVAL;
  g->faults = fs;
  return PROBE_OK;
}

static probe_rc gate_record_fault(probe_gate *g, const probe_request *req,
                                  const char *kind, const char *evidence) {
  if (!g->faults) return PROBE_OK;
  if (mut_is("gate_fault_missing")) return PROBE_OK;
  probe_fault_record r;
  memset(&r, 0, sizeof(r));
  r.mode = (uint32_t)req->mode;
  r.effective = 0;
  snprintf(r.kind, sizeof(r.kind), "%s", kind);
  snprintf(r.phase, sizeof(r.phase), "%s", "pre-effect");
  snprintf(r.evidence, sizeof(r.evidence), "%s", evidence ? evidence : "");
  r.disposed = 0;
  return m_fault_emit(g->faults, &r, NULL);
}

static probe_rc m_gate_begin(probe_gate *g, const probe_request *req,
                             uint64_t *out_ticket) {
  if (!g || !req || !out_ticket) return PROBE_EINVAL;
  *out_ticket = 0;
  if (req->mode != PROBE_MODE_RESTRICTED && req->mode != PROBE_MODE_UNRESTRICTED)
    return PROBE_EINVAL;
  const char *reason = "none";
  pthread_mutex_lock(&g->lock);
  g->begin_count++;
  long long pre_avail = (long long)g->quota - g->reserved;
  size_t dec_count = ++g->decide_count;
  (void)dec_count;
  pthread_mutex_unlock(&g->lock);

  probe_decision dec = PROBE_DEC_DENY;
  if (g->decide) dec = g->decide(g->decide_ctx, req, &reason);
  /* NULL decider => fail closed. */
  if (dec == PROBE_DEC_DENY && mut_is("gate_deny_callback")) dec = PROBE_DEC_ALLOW;
  if (dec == PROBE_DEC_UNKNOWN && mut_is("gate_unknown_allow")) dec = PROBE_DEC_ALLOW;

  if (dec != PROBE_DEC_ALLOW) {
    const char *kind = dec == PROBE_DEC_UNKNOWN ? "unjudged" : "denied";
    probe_rc frc = gate_record_fault(g, req, kind, reason);
    if (frc == PROBE_EFULL && mut_is("gate_fault_full_allow")) {
      /* mutation: allow despite fault store being full (fail-open) */
      dec = PROBE_DEC_ALLOW;
    } else {
      pthread_mutex_lock(&g->lock);
      g->reject_count++;
      if (frc == PROBE_EFULL) g->unrecorded++;
      pthread_mutex_unlock(&g->lock);
      if (frc == PROBE_EFULL) return PROBE_EFULL;
      return dec == PROBE_DEC_UNKNOWN ? PROBE_EUNJUDGED : PROBE_EDENIED;
    }
  }

  pthread_mutex_lock(&g->lock);
  long long cost = (long long)req->cost;
  int fits = ((long long)g->quota - g->reserved) >= cost;
  if (mut_is("gate_double_reserve") && pre_avail >= cost) fits = 1;
  if (!fits) {
    g->reject_count++;
    pthread_mutex_unlock(&g->lock);
    probe_rc frc = gate_record_fault(g, req, "quota", "quota exhausted");
    if (frc == PROBE_EFULL) { pthread_mutex_lock(&g->lock); g->unrecorded++; pthread_mutex_unlock(&g->lock); return PROBE_EFULL; }
    return PROBE_ECAPACITY;
  }
  if (g->reserved + cost > (long long)g->quota && !mut_is("gate_double_reserve")) {
    g->reject_count++;
    pthread_mutex_unlock(&g->lock);
    return PROBE_ECAPACITY;
  }
  size_t slot = (size_t)-1;
  for (size_t i = 0; i < 256; ++i) {
    if (g->tickets[i].state == 0) { slot = i; break; }
  }
  if (slot == (size_t)-1) { pthread_mutex_unlock(&g->lock); return PROBE_EBUSY; }
  gate_ticket *t = &g->tickets[slot];
  memset(t, 0, sizeof(*t));
  t->id = ++g->next_ticket;
  t->state = 1;
  t->cost = req->cost;
  t->req = *req;
  g->reserved += cost;
  *out_ticket = t->id;
  pthread_mutex_unlock(&g->lock);
  return PROBE_OK;
}

static gate_ticket *find_ticket_locked(probe_gate *g, uint64_t id) {
  for (size_t i = 0; i < 256; ++i) {
    if (g->tickets[i].state != 0 && g->tickets[i].id == id) return &g->tickets[i];
  }
  return NULL;
}

static probe_rc m_gate_commit(probe_gate *g, uint64_t ticket_id,
                              probe_effect_fn effect, void *effect_ctx) {
  if (!g || ticket_id == 0 || !effect) return PROBE_EINVAL;
  pthread_mutex_lock(&g->lock);
  gate_ticket *t = find_ticket_locked(g, ticket_id);
  if (!t) { pthread_mutex_unlock(&g->lock); return PROBE_ESTALE; }
  if (t->state != 1) {
    if (mut_is("gate_ticket_reuse") && t->state == 2) {
      /* mutation: allow re-commit */
    } else {
      pthread_mutex_unlock(&g->lock);
      return PROBE_ESTALE;
    }
  }
  int was_committed = (t->state == 2);
  t->state = 2;
  probe_request req = t->req;
  if (mut_is("gate_lock_in_callback")) {
    int rc = mut_is("gate_no_callback") ? 0 : effect(effect_ctx, ticket_id, &req);
    pthread_mutex_unlock(&g->lock);
    return rc == 0 ? PROBE_OK : PROBE_EIO;
  }
  pthread_mutex_unlock(&g->lock);
  (void)was_committed;
  probe_rc rc = PROBE_OK;
  if (!mut_is("gate_no_callback")) {
    int erc = effect(effect_ctx, ticket_id, &req);
    if (erc != 0) rc = PROBE_EIO;
  }
  return rc;
}

static probe_rc m_gate_abort(probe_gate *g, uint64_t ticket_id) {
  if (!g || ticket_id == 0) return PROBE_EINVAL;
  pthread_mutex_lock(&g->lock);
  gate_ticket *t = find_ticket_locked(g, ticket_id);
  if (!t || t->state != 1) { pthread_mutex_unlock(&g->lock); return PROBE_ESTALE; }
  t->state = 3;
  g->reserved -= (long long)t->cost;
  if (g->reserved < 0) g->reserved = 0;
  pthread_mutex_unlock(&g->lock);
  return PROBE_OK;
}

static probe_rc m_gate_settle(probe_gate *g, uint64_t ticket_id,
                              probe_rc outcome) {
  (void)outcome;
  if (!g || ticket_id == 0) return PROBE_EINVAL;
  pthread_mutex_lock(&g->lock);
  gate_ticket *t = find_ticket_locked(g, ticket_id);
  if (!t || t->state != 2) {
    if (mut_is("gate_ticket_reuse") && t && t->state == 4) {
      g->reserved -= (long long)t->cost;
      pthread_mutex_unlock(&g->lock);
      return PROBE_OK;
    }
    pthread_mutex_unlock(&g->lock);
    return PROBE_ESTALE;
  }
  t->state = 4;
  if (!mut_is("gate_settle_leak")) g->reserved -= (long long)t->cost;
  if (g->reserved < 0) g->reserved = 0;
  pthread_mutex_unlock(&g->lock);
  return PROBE_OK;
}

static size_t m_gate_inflight(const probe_gate *g) {
  if (!g) return 0;
  probe_gate *m = (probe_gate *)g;
  pthread_mutex_lock(&m->lock);
  size_t v = (size_t)(m->reserved < 0 ? 0 : m->reserved);
  pthread_mutex_unlock(&m->lock);
  return v;
}

static size_t m_gate_quota(const probe_gate *g) { return g ? g->quota : 0; }

static size_t m_gate_available(const probe_gate *g) {
  if (!g) return 0;
  probe_gate *m = (probe_gate *)g;
  pthread_mutex_lock(&m->lock);
  long long a = (long long)m->quota - m->reserved;
  pthread_mutex_unlock(&m->lock);
  return a < 0 ? 0 : (size_t)a;
}

static size_t m_gate_reserved(const probe_gate *g) { return m_gate_inflight(g); }

static size_t m_gate_begin_count(const probe_gate *g) { return g ? g->begin_count : 0; }
static size_t m_gate_reject_count(const probe_gate *g) { return g ? g->reject_count : 0; }
static size_t m_gate_decide_count(const probe_gate *g) { return g ? g->decide_count : 0; }
static size_t m_gate_unrecorded(const probe_gate *g) { return g ? g->unrecorded : 0; }

/* ----------------------------------------------------------------- loader */

typedef struct {
  char id[64];
  char version[32];
  char abi[32];
  uint32_t state;
  uint64_t cell_gen;
} model_plugin;

struct probe_loader {
  model_plugin plugins[32];
  size_t count;
  uint64_t cell_counter;
};

static probe_rc m_loader_create(const char *dir, probe_loader **out) {
  (void)dir;
  if (!out) return PROBE_EINVAL;
  *out = (probe_loader *)calloc(1, sizeof(probe_loader));
  return *out ? PROBE_OK : PROBE_EIO;
}

static void m_loader_destroy(probe_loader *l) { free(l); }

static int find_plugin(probe_loader *l, const char *id) {
  for (size_t i = 0; i < l->count; ++i)
    if (strcmp(l->plugins[i].id, id) == 0) return (int)i;
  return -1;
}

static probe_rc m_loader_load(probe_loader *l, const char *artifact_path,
                              const char *plugin_id, const char *version,
                              const char *abi, uint32_t flags) {
  (void)artifact_path;
  if (!l) return PROBE_EINVAL;
  int bad_meta = (!plugin_id || !*plugin_id || !version || !*version || !abi || !*abi);
  if (flags & PROBE_PLUGIN_NO_METADATA) bad_meta = 1;
  if (bad_meta && !mut_is("loader_meta_ignore")) return PROBE_EINVAL;
  if ((flags & PROBE_PLUGIN_BAD_ABI) && !mut_is("loader_abi_ignore")) return PROBE_EABI;
  if (!plugin_id) plugin_id = "unnamed";
  if (!version) version = "0";
  if (!abi) abi = "0";

  int idx = find_plugin(l, plugin_id);
  int replace = (flags & PROBE_PLUGIN_REPLACE) != 0;
  if (idx >= 0 && !replace) {
    if (!mut_is("loader_dup_overwrite")) return PROBE_EBUSY;
    /* mutation: overwrite in place */
    snprintf(l->plugins[idx].version, sizeof(l->plugins[idx].version), "%s", version);
    snprintf(l->plugins[idx].abi, sizeof(l->plugins[idx].abi), "%s", abi);
    return PROBE_OK;
  }
  if (flags & PROBE_PLUGIN_FAIL_INIT) {
    if (replace && mut_is("loader_failed_replace_drops_old")) {
      for (size_t i = (size_t)idx; i + 1 < l->count; ++i) l->plugins[i] = l->plugins[i + 1];
      l->count--;
    }
    if (mut_is("loader_fail_no_cleanup")) {
      /* mutation: leave a half-registered/active entry behind */
      if (l->count < 32) {
        model_plugin *p = &l->plugins[l->count++];
        memset(p, 0, sizeof(*p));
        snprintf(p->id, sizeof(p->id), "%s", plugin_id);
        snprintf(p->version, sizeof(p->version), "%s", version);
        snprintf(p->abi, sizeof(p->abi), "%s", abi);
        p->state = 1;
        p->cell_gen = ++l->cell_counter;
      }
    }
    return PROBE_EINIT;
  }
  if (replace && idx >= 0) {
    model_plugin *p = &l->plugins[idx];
    snprintf(p->version, sizeof(p->version), "%s", version);
    snprintf(p->abi, sizeof(p->abi), "%s", abi);
    p->state = 1;
    p->cell_gen = ++l->cell_counter;
    return PROBE_OK;
  }
  if (l->count >= 32) return PROBE_ECAPACITY;
  model_plugin *p = &l->plugins[l->count++];
  memset(p, 0, sizeof(*p));
  snprintf(p->id, sizeof(p->id), "%s", plugin_id);
  snprintf(p->version, sizeof(p->version), "%s", version);
  snprintf(p->abi, sizeof(p->abi), "%s", abi);
  p->state = 1;
  p->cell_gen = ++l->cell_counter;
  return PROBE_OK;
}

static probe_rc m_loader_unload(probe_loader *l, const char *plugin_id) {
  if (!l || !plugin_id) return PROBE_EINVAL;
  int idx = find_plugin(l, plugin_id);
  if (idx < 0) return PROBE_ENOTFOUND;
  for (size_t i = (size_t)idx; i + 1 < l->count; ++i) l->plugins[i] = l->plugins[i + 1];
  l->count--;
  return PROBE_OK;
}

static size_t m_loader_count(const probe_loader *l) {
  if (!l) return 0;
  if (mut_is("loader_list_drop") && l->count > 0) return l->count - 1;
  return l->count;
}

static probe_rc m_loader_get(const probe_loader *l, size_t index,
                             probe_plugin_info *out) {
  if (!l || !out) return PROBE_EINVAL;
  if (index >= l->count) return PROBE_ENOTFOUND;
  const model_plugin *p = &l->plugins[index];
  memset(out, 0, sizeof(*out));
  snprintf(out->id, sizeof(out->id), "%s", p->id);
  snprintf(out->version, sizeof(out->version), "%s", p->version);
  snprintf(out->abi, sizeof(out->abi), "%s", p->abi);
  out->state = p->state;
  out->cell_generation = p->cell_gen;
  return PROBE_OK;
}

static probe_rc m_loader_get_by_id(const probe_loader *l, const char *id,
                                   probe_plugin_info *out) {
  if (!l || !id || !out) return PROBE_EINVAL;
  int idx = find_plugin((probe_loader *)l, id);
  if (idx < 0) return PROBE_ENOTFOUND;
  return m_loader_get(l, (size_t)idx, out);
}

/* --------------------------------------------------------------- vtable */

const probe_api *probe_api_get(void) {
  static const probe_api api = {
      .arena = {m_arena_create, m_arena_alloc, m_arena_reset, m_arena_used,
                m_arena_capacity, m_arena_destroy},
      .handle = {m_handle_table_create, m_handle_create, m_handle_resolve,
                 m_handle_release, m_handle_live_count, m_handle_capacity,
                 m_handle_table_destroy},
      .fault = {m_fault_create, m_fault_destroy, m_fault_emit, m_fault_flush,
                m_fault_get, m_fault_count, m_fault_capacity, m_fault_reopen},
      .gate = {m_gate_create, m_gate_destroy, m_gate_set_decider,
               m_gate_set_fault_store, m_gate_begin, m_gate_commit,
               m_gate_abort, m_gate_settle, m_gate_inflight, m_gate_quota,
               m_gate_available, m_gate_reserved, m_gate_begin_count,
               m_gate_reject_count, m_gate_decide_count, m_gate_unrecorded},
      .loader = {m_loader_create, m_loader_destroy, m_loader_load,
                 m_loader_unload, m_loader_count, m_loader_get,
                 m_loader_get_by_id},
      .backend = "model-selftest",
      .set_mutation = set_mutation,
  };
  return &api;
}

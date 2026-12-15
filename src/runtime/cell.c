/* Local execution authority. All public observations linearize under mu.
 * No plugin, destructor, Python or loader call holds mu. A single call pin
 * protects private state; control changes can still close admission. */
#include "runtime/loader.h"
#include "runtime/outbox_internal.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
  lv_arena *arena;
  lv_cs *cs;
} rules;
typedef struct {
  uint64_t id, subject, revision, quota, used;
  lv_lease lease;
  rules rights;
} binding;
typedef struct {
  uint64_t id, parent, provides, requires, mask;
  binding *group;
  bool end, busy, marked;
  lv_task_view view;
} task;
struct lv_cell {
  pthread_mutex_t mu;
  uint64_t realm, instance, issuer, quota, last, policy, policy_revision;
  bool governed;
  lv_definition def;
  lv_route routes[LV_OP_MAX];
  rules ceiling;
  binding *groups;
  uint32_t ng;
  task *tasks;
  uint32_t nt;
  lv_loaded active, candidate, retired;
  bool managing, prepared, fenced, closing;
  lv_cell_view status;
};
#define LOCK(c) pthread_mutex_lock(&(c)->mu)
#define DONE(c, e)                                                             \
  do {                                                                         \
    lv_err result_ = (e);                                                      \
    pthread_mutex_unlock(&(c)->mu);                                            \
    return result_;                                                            \
  } while (0)
static lv_err now(uint64_t *n) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts))
    return E_INTERNAL;
  *n = (uint64_t)ts.tv_sec * UINT64_C(1000000000) + ts.tv_nsec;
  return LV_OK;
}
static lv_err copy_rules(const lv_cs *src, rules *dst) {
  uint32_t count = lv_cs_count(src);
  if (!count)
    return E_UNJUDGED;
  size_t size = 256 + (size_t)count * 128;
  for (uint32_t i = 0; i < count; i++) {
    const char *k = lv_cs_key_at(src, i);
    size += strlen(k) + strlen(lv_cs_provenance(src, k));
  }
  lv_arena *a = lv_arena_create(size);
  if (!a)
    return E_ARENA_FULL;
  lv_cs *cs = NULL;
  lv_err e = lv_cs_merge(a, &src, 1, &cs);
  if (e != LV_OK) {
    lv_arena_destroy(a);
    return e;
  }
  *dst = (rules){a, cs};
  return LV_OK;
}
static binding *group(lv_cell *c, uint64_t id) {
  for (unsigned i = 0; i < c->ng; i++)
    if (c->groups[i].id == id)
      return &c->groups[i];
  return NULL;
}
static task *find(lv_cell *c, uint64_t id) {
  if (id)
    for (unsigned i = 0; i < c->nt; i++)
      if (c->tasks[i].id == id)
        return &c->tasks[i];
  return NULL;
}
static task *provider(lv_cell *c, task *t) {
  if (t->requires)
    for (unsigned i = 0; i < c->nt; i++) {
      task *p = c->tasks + i;
      if (p->id && !p->end && p->group == t->group &&
          p->provides == t->requires)
        return p;
    }
  return NULL;
}
/* A new service can close a chain through a child's ownership edge even if
 * service edges alone are acyclic. Mark tasks whose cleanup no longer depends
 * on another unmarked task. No recursion or graph allocation during spawn. */
static bool circular(lv_cell *c, task *added) {
  for (unsigned i = 0; i < c->nt; i++) {
    task *t = c->tasks + i;
    t->marked = !t->id || t->end;
  }
  bool changed;
  do {
    changed = false;
    for (unsigned i = 0; i < c->nt; i++) {
      task *t = c->tasks + i;
      if (t->marked)
        continue;
      task *p = provider(c, t), *owner = find(c, t->parent);
      if ((!p || p->marked) && (!owner || owner->marked)) {
        t->marked = true;
        changed = true;
      }
    }
  } while (changed && !added->marked);
  return !added->marked;
}
static bool ready(const task *t) {
  return t->view.state == ST_READY || t->view.state == ST_RUNNING;
}
static bool referenced(lv_cell *c, task *t) {
  for (unsigned j = 0; j < c->nt; j++) {
    task *u = &c->tasks[j];
    if (u->id && u->view.state != ST_DESTROYED &&
        ((t->end && u->parent == t->id) || u->view.retiring == t->id ||
         u->view.committed == t->id))
      return true;
  }
  return false;
}
/* Topology changes only. Stop dependents before reclaiming the provider.
 * A retained reference never authorizes a new call. Persistent tasks can
 * resume with a new provider; an ended intent can never become ready again. */
static void refresh(lv_cell *c) {
  bool changed;
  do {
    changed = false;
    for (unsigned i = 0; i < c->nt; i++) {
      task *t = c->tasks + i;
      lv_task_view *v = &t->view;
      if (!t->id || v->state == ST_DESTROYED)
        continue;
      task *parent = find(c, t->parent);
      if (parent && parent->end && !t->end) {
        t->end = true;
        changed = true;
      }
      task *p = provider(c, t);
      v->desired = (!t->end && p && ready(p)) ? p->id : 0;
      bool avail = !t->end && (!t->requires || v->desired);
      if (ready(t) && (!avail || v->committed != v->desired)) {
        v->retiring = v->committed;
        v->committed = 0;
        v->state = ST_DRAINING;
        changed = true;
      }
      if (!t->busy && v->state == ST_DRAINING && !referenced(c, t)) {
        v->retiring = 0;
        v->state = ST_LOADING;
        changed = true;
      }
      if (v->state == ST_LOADING) {
        if (t->end && !referenced(c, t)) {
          v->state = ST_DESTROYED;
          v->value = (lv_value){0};
          --c->status.live_tasks;
          changed = true;
        } else if (avail) {
          v->state = ST_READY;
          v->committed = v->desired;
          ++v->cycle;
          changed = true;
        }
      }
    }
  } while (changed);
}
static lv_err identity(lv_cell *c, const lv_task_ref *r, binding **b) {
  if (!r || !r->task)
    return E_TYPE_MISMATCH;
  if (r->realm != c->realm || r->instance != c->instance)
    return E_STALE_HANDLE;
  *b = group(c, r->group);
  if (!*b || !r->group)
    return E_UNJUDGED;
  if ((*b)->subject != r->subject)
    return E_OWNER_MISMATCH;
  if ((*b)->revision != r->revision)
    return E_STALE_HANDLE;
  return LV_OK;
}
static lv_err live(binding *b) {
  uint64_t n;
  if (now(&n) != LV_OK)
    return E_INTERNAL;
  return lv_lease_active(&b->lease, n) == TRI_LEGAL ? LV_OK : E_LEASE_EXPIRED;
}
static lv_err allowed(lv_cell *c, binding *b, uint64_t mask) {
  if (mask >> c->def.count)
    return E_OUT_OF_SCOPE;
  lv_err rc = LV_OK;
  for (unsigned i = 0; i < c->def.count; i++)
    if (mask & (UINT64_C(1) << i)) {
      lv_err e =
          lv_cs_judge(b->rights.cs, c->def.methods[i].target, UINT64_C(1) << i);
      if (e == E_OUT_OF_SCOPE)
        return e;
      if (e != LV_OK)
        rc = e;
    }
  return rc;
}
static bool has_module(const lv_loaded *m) { return m->opened || m->library; }
void lv_cell_policy(lv_cell *c, uint64_t mask) {
  LOCK(c);
  c->governed = true;
  if (c->policy != mask) {
    c->policy = mask;
    ++c->policy_revision;
  }
  pthread_mutex_unlock(&c->mu);
}
static void release_cell(lv_cell *c) {
  for (unsigned i = 0; i < c->ng; i++)
    lv_arena_destroy(c->groups[i].rights.arena);
  lv_arena_destroy(c->ceiling.arena);
  free(c->groups);
  free(c->tasks);
  pthread_mutex_destroy(&c->mu);
  free(c);
}
lv_err lv_cell_create(const lv_cell_spec *s, lv_cell **out) {
  if (!out)
    return E_INTERNAL;
  *out = NULL;
  if (!s || !lv_definition_valid(s->definition) || !s->realm || !s->instance ||
      !s->issuer || !s->max_groups || !s->max_tasks)
    return E_TYPE_MISMATCH;
  lv_cell *c = calloc(1, sizeof *c);
  if (!c)
    return E_ARENA_FULL;
  if (pthread_mutex_init(&c->mu, NULL)) {
    free(c);
    return E_INTERNAL;
  }
  c->status.state = ST_LOADING;
  c->groups = calloc(s->max_groups, sizeof(binding));
  c->tasks = calloc(s->max_tasks, sizeof(task));
  if (!c->groups || !c->tasks) {
    release_cell(c);
    return E_ARENA_FULL;
  }
  c->ng = s->max_groups;
  c->nt = s->max_tasks;
  c->realm = s->realm;
  c->instance = s->instance;
  c->issuer = s->issuer;
  c->quota = s->quota;
  c->def = *s->definition;
  c->policy = UINT64_MAX;
  lv_err e = copy_rules(s->ceiling, &c->ceiling);
  if (e == LV_OK)
    e = lv_load(&c->def, &s->source, &c->active);
  if (e != LV_OK) {
    if (lv_unload(&c->active) == LV_OK)
      release_cell(c);
    else {
      c->closing = true;
      c->status.state = ST_FAILED;
      *out = c;
    }
    return e;
  }
  c->status.generation = 1;
  c->status.state = ST_READY;
  *out = c;
  return LV_OK;
}
lv_err lv_cell_status(lv_cell *c, lv_cell_view *out) {
  if (!c || !out)
    return E_INTERNAL;
  LOCK(c);
  *out = c->status;
  DONE(c, LV_OK);
}
lv_err lv_cell_task(lv_cell *c, uint64_t id, lv_task_view *out) {
  if (!c || !out)
    return E_INTERNAL;
  LOCK(c);
  task *t = find(c, id);
  if (!t)
    DONE(c, E_STALE_HANDLE);
  *out = t->view;
  DONE(c, LV_OK);
}

lv_err lv_cell_bind(lv_cell *c, const lv_grant *g, uint64_t prev) {
  if (!c || !g)
    return E_INTERNAL;
  if (g->realm != c->realm || g->instance != c->instance)
    return E_STALE_HANDLE;
  if (g->issuer != c->issuer || !g->group || !g->subject)
    return E_OWNER_MISMATCH;
  if (prev == UINT64_MAX || g->revision != prev + 1)
    return E_STALE_HANDLE;
  lv_tri sub = lv_cs_subset(g->rights, c->ceiling.cs);
  if (sub == TRI_PROBLEM || g->quota > c->quota)
    return E_OUT_OF_SCOPE;
  if (sub != TRI_LEGAL)
    return E_UNJUDGED;
  rules snapshot;
  lv_err e = copy_rules(g->rights, &snapshot);
  if (e != LV_OK)
    return e;
  LOCK(c);
  binding *b = group(c, g->group);
  if (!b)
    b = group(c, 0);
  uint64_t n;
  lv_lease lease;
  if (c->closing)
    e = E_DESTROYED;
  else if (!b)
    e = E_ARENA_FULL;
  else if (b->revision != prev)
    e = E_STALE_HANDLE;
  else if (b->id && b->subject != g->subject)
    e = E_OWNER_MISMATCH;
  else if (now(&n) != LV_OK)
    e = E_INTERNAL;
  else
    e = lv_lease_issue(&lease, n, g->expiry_ns, LEASE_RECLAIM);
  if (e == LV_OK) {
    rules old = b->rights;
    *b = (binding){g->group, g->subject, g->revision, g->quota,
                   b->used,  lease,      snapshot};
    snapshot = old;
  }
  pthread_mutex_unlock(&c->mu);
  lv_arena_destroy(snapshot.arena);
  return e;
}
lv_err lv_cell_spawn(lv_cell *c, const lv_task_ref *r, const lv_plan *plan) {
  if (!c || !plan || plan->initial.len > LV_VALUE_MAX)
    return E_TYPE_MISMATCH;
  LOCK(c);
  binding *b = NULL;
  lv_err e = identity(c, r, &b);
  if (e != LV_OK)
    DONE(c, e);
  if (c->status.state != ST_READY || c->managing)
    DONE(c, E_NOT_READY);
  if (!c->policy || (plan->mask & ~c->policy))
    DONE(c, E_OUT_OF_SCOPE);
  if (r->task <= c->last)
    DONE(c, E_STALE_HANDLE);
  if ((e = live(b)) != LV_OK || (e = allowed(c, b, plan->mask)) != LV_OK)
    DONE(c, e);
  task *p = find(c, plan->parent);
  if (plan->parent &&
      (!p || p->group != b || !ready(p) || (plan->mask & ~p->mask)))
    DONE(c, E_OUT_OF_SCOPE);
  task *slot = NULL;
  for (unsigned i = 0; i < c->nt; i++) {
    task *t = c->tasks + i;
    if (!t->id || t->view.state == ST_DESTROYED) {
      if (!slot)
        slot = t;
      continue;
    }
    if (plan->provides && t->group == b && t->provides == plan->provides)
      DONE(c, E_TYPE_MISMATCH);
  }
  if (!slot)
    DONE(c, E_ARENA_FULL);
  task proposed = {.id = r->task,
                   .parent = plan->parent,
                   .provides = plan->provides,
                   .requires = plan->requires,
                   .mask = plan->mask,
                   .group = b,
                   .view = {.state = ST_LOADING, .value = plan->initial}};
  uint64_t policy_revision = c->policy_revision;
  task saved = *slot;
  *slot = proposed;
  bool cycle = circular(c, slot);
  *slot = saved;
  if (cycle)
    DONE(c, E_TYPE_MISMATCH);
  c->managing = true;
  pthread_mutex_unlock(&c->mu);
  e = c->active.ops->accept(c->active.object, &proposed.view.value);
  LOCK(c);
  c->managing = false;
  if (e != LV_OK)
    DONE(c, e);
  if (b->revision != r->revision || c->policy_revision != policy_revision)
    DONE(c, E_STALE_HANDLE);
  if ((e = live(b)) != LV_OK)
    DONE(c, e);
  *slot = proposed;
  c->last = r->task;
  ++c->status.live_tasks;
  refresh(c);
  DONE(c, LV_OK);
}
lv_err lv_cell_stop(lv_cell *c, const lv_task_ref *r) {
  if (!c)
    return E_INTERNAL;
  LOCK(c);
  binding *b;
  lv_err e = identity(c, r, &b);
  if (e != LV_OK)
    DONE(c, e);
  if (c->managing)
    DONE(c, E_NOT_READY);
  task *t = find(c, r->task);
  if (!t || t->group != b)
    DONE(c, E_STALE_HANDLE);
  t->end = true;
  refresh(c);
  DONE(c, t->view.state == ST_DESTROYED ? LV_OK : E_DRAINING);
}
static bool equal(const lv_value *a, const lv_value *b) {
  return a->len == b->len && !memcmp(a->bytes, b->bytes, a->len);
}
lv_err lv_cell_route(lv_cell *c, uint32_t op, const lv_route *route) {
  if (!c || op >= c->def.count || !c->def.methods[op].mutates)
    return E_TYPE_MISMATCH;
  lv_err e = lv_route_check(route);
  if (e != LV_OK)
    return e;
  LOCK(c);
  if (c->last || c->managing || c->prepared || c->closing ||
      c->routes[op].store)
    DONE(c, E_NOT_READY);
  for (unsigned i = 0; i < c->ng; i++)
    if (c->groups[i].id)
      DONE(c, E_NOT_READY);
  c->routes[op] = *route;
  DONE(c, LV_OK);
}
static lv_err invoke(lv_cell *c, const lv_task_ref *r, uint64_t gen,
                     uint32_t op, const lv_value *input, lv_value *out,
                     uint64_t operation) {
  if (!c || !r || !input || !out)
    return E_INTERNAL;
  LOCK(c);
  if (gen != c->status.generation)
    DONE(c, E_STALE_HANDLE);
  if (c->closing)
    DONE(c, E_DESTROYED);
  if (c->prepared)
    DONE(c, E_DRAINING);
  if (op >= c->def.count || input->len > c->def.methods[op].max_in)
    DONE(c, E_TYPE_MISMATCH);
  binding *b;
  lv_err e = identity(c, r, &b);
  if (e != LV_OK)
    DONE(c, e);
  task *t = find(c, r->task);
  if (!t || t->group != b)
    DONE(c, E_STALE_HANDLE);
  if (t->end)
    DONE(c, E_DESTROYED);
  if ((e = live(b)) != LV_OK)
    DONE(c, e);
  uint64_t bit = UINT64_C(1) << op;
  e = lv_cs_judge(b->rights.cs, c->def.methods[op].target, bit);
  if (e != LV_OK)
    DONE(c, e);
  if (!(t->mask & c->policy & bit))
    DONE(c, E_OUT_OF_SCOPE);
  if (b->used >= b->quota || c->status.used >= c->quota)
    DONE(c, E_POOL_FULL);
  if (c->managing || !ready(t) || c->status.inflight ||
      c->status.started == UINT64_MAX)
    DONE(c, E_NOT_READY);
  const lv_route *route = &c->routes[op];
  if ((operation != 0) != (route->store != NULL))
    DONE(c, E_OUT_OF_SCOPE);
  const lv_method *m = &c->def.methods[op];
  task *p = find(c, t->view.committed);
  lv_value state = t->view.value, dep = p ? p->view.value : (lv_value){0};
  uint64_t rev = b->revision, policy_revision = c->policy_revision;
  t->busy = true;
  t->view.state = ST_RUNNING;
  c->status.state = ST_RUNNING;
  ++c->status.started;
  ++c->status.inflight;
  pthread_mutex_unlock(&c->mu);
  lv_result proposal = {0};
  e = c->active.ops->apply(c->active.object, op, input, &state, &dep,
                           &proposal);
  if (e == LV_OK &&
      (proposal.output.len > m->max_out || proposal.next.len > LV_VALUE_MAX ||
       (!m->mutates && !equal(&proposal.next, &state))))
    e = E_TYPE_MISMATCH;
  if (e == LV_OK && m->mutates)
    e = c->active.ops->accept(c->active.object, &proposal.next);
  lv_delivery record;
  if (e == LV_OK && operation) {
    if (!equal(&state, &proposal.next))
      e = E_TYPE_MISMATCH;
    else {
      record = (lv_delivery){.operation = operation,
                             .generation = gen,
                             .owner = route->owner,
                             .destination = route->destination,
                             .disposition = route->disposition,
                             .task = *r,
                             .method = op,
                             .impact = route->impact,
                             .payload = proposal.output};
      e = lv_delivery_claim(route, &record);
    }
  }
  LOCK(c);
  if (e == LV_OK) {
    if (t->end || !ready(t))
      e = E_DRAINING;
    else if (b->revision != rev || c->policy_revision != policy_revision)
      e = E_STALE_HANDLE;
    else
      e = live(b);
  }
  if (e == LV_OK && operation) {
    /* Linearization: the immutable intent is durable and rights still current.
     * Consume the reservation once, including unknown outcomes. A revocation
     * after this point cannot turn the accepted send into a second new request.
     */
    ++c->status.used;
    ++b->used;
    pthread_mutex_unlock(&c->mu);
    uint64_t evidence = route->send(&record, route->ctx);
    e = evidence
            ? lv_delivery_resolve(route, operation, RES_COMMITTED, evidence)
            : E_UNJUDGED;
    LOCK(c);
    if (e == LV_OK)
      ++c->status.committed;
  } else if (e == LV_OK) {
    if (m->mutates)
      t->view.value = proposal.next;
    *out = proposal.output;
    ++c->status.committed;
    ++c->status.used;
    ++b->used;
  }
  t->busy = false;
  if (t->view.state == ST_RUNNING)
    t->view.state = ST_READY;
  --c->status.inflight;
  c->status.state = c->closing || c->prepared ? ST_DRAINED : ST_READY;
  if (t->view.state == ST_DRAINING)
    refresh(c);
  DONE(c, e);
}

lv_err lv_cell_invoke(lv_cell *c, const lv_task_ref *r, uint64_t gen,
                      uint32_t op, const lv_value *input, lv_value *out) {
  return invoke(c, r, gen, op, input, out, 0);
}
lv_err lv_cell_deliver(lv_cell *c, const lv_task_ref *r, uint64_t gen,
                       uint32_t op, const lv_value *input, uint64_t operation) {
  if (!operation)
    return E_TYPE_MISMATCH;
  lv_value out;
  return invoke(c, r, gen, op, input, &out, operation);
}
static lv_err prepare(lv_cell *c, uint64_t gen, const lv_source *s,
                      bool service) {
  if (!c || !s)
    return E_INTERNAL;
  LOCK(c);
  if (gen != c->status.generation)
    DONE(c, E_STALE_HANDLE);
  if (c->managing || c->prepared || c->closing || has_module(&c->retired))
    DONE(c, E_NOT_READY);
  if (c->governed != service)
    DONE(c, E_OUT_OF_SCOPE);
  if (service && c->status.inflight)
    DONE(c, E_DRAINING);
  if (gen > UINT64_MAX - 2)
    DONE(c, E_ARENA_FULL);
  c->managing = true;
  pthread_mutex_unlock(&c->mu);
  lv_loaded next = {0};
  lv_err e = lv_load(&c->def, s, &next);
  if (e != LV_OK) {
    lv_err cleanup = lv_unload(&next);
    if (cleanup != LV_OK)
      e = cleanup;
  }
  LOCK(c);
  c->managing = false;
  if (e != LV_OK) {
    c->retired = next;
    DONE(c, e);
  }
  c->candidate = next;
  c->prepared = true;
  c->status.state = c->status.inflight ? ST_DRAINING : ST_DRAINED;
  DONE(c, LV_OK);
}
lv_err lv_cell_prepare(lv_cell *c, uint64_t gen, const lv_source *s) {
  return prepare(c, gen, s, false);
}
static lv_err fence(lv_cell *c, uint64_t gen, bool service) {
  if (c && c->governed != service)
    return E_OWNER_MISMATCH;
  if (!c)
    return E_INTERNAL;
  LOCK(c);
  if (gen != c->status.generation)
    DONE(c, E_STALE_HANDLE);
  if (c->managing || !c->prepared || c->fenced)
    DONE(c, E_NOT_READY);
  if (c->status.inflight)
    DONE(c, E_DRAINING);
  c->managing = true;
  pthread_mutex_unlock(&c->mu);
  lv_err e = LV_OK;
  /* State is owned by the cell, not by an unloaded DSO. Validate a copy of
   * every live value; a rejected import cannot modify the retained baseline. */
  for (unsigned i = 0; i < c->nt && e == LV_OK; i++) {
    task *t = c->tasks + i;
    if (!t->id || t->view.state == ST_DESTROYED)
      continue;
    lv_value state = t->view.value;
    e = c->candidate.ops->accept(c->candidate.object, &state);
    if (e == LV_OK && !equal(&t->view.value, &state))
      e = E_TYPE_MISMATCH;
  }
  LOCK(c);
  c->managing = false;
  if (e == LV_OK) {
    ++c->status.generation;
    c->fenced = true;
  }
  DONE(c, e);
}
lv_err lv_cell_fence(lv_cell *c, uint64_t gen) { return fence(c, gen, false); }
static lv_err decide(lv_cell *c, uint64_t gen, bool commit, bool service,
                     uint64_t mask) {
  if (c && c->governed != service)
    return E_OWNER_MISMATCH;
  if (!c)
    return E_INTERNAL;
  LOCK(c);
  if (gen != c->status.generation)
    DONE(c, E_STALE_HANDLE);
  if (c->managing || !c->prepared || c->status.inflight ||
      (commit && !c->fenced))
    DONE(c, E_NOT_READY);
  if (commit) {
    c->retired = c->active;
    c->active = c->candidate;
    if (service) {
      c->policy = mask;
      ++c->policy_revision;
    }
  } else {
    c->retired = c->candidate;
    ++c->status.generation;
  }
  c->candidate = (lv_loaded){0};
  c->fenced = false;
  c->prepared = false;
  c->status.state = ST_READY;
  DONE(c, LV_OK);
}
lv_err lv_cell_decide(lv_cell *c, uint64_t gen, bool commit) {
  return decide(c, gen, commit, false, 0);
}
lv_err lv_cell_switch_service(lv_cell *c, uint64_t gen, const lv_source *src,
                              uint64_t mask, bool commit) {
  lv_err e = prepare(c, gen, src, true);
  if (e != LV_OK)
    return e;
  e = fence(c, gen, true);
  if (e != LV_OK) {
    lv_err aborted = decide(c, gen, false, true, 0);
    return aborted == LV_OK ? e : aborted;
  }
  return decide(c, gen + 1, commit, true, mask);
}
lv_err lv_cell_retire(lv_cell *c) {
  if (!c)
    return E_INTERNAL;
  LOCK(c);
  if (c->managing || !has_module(&c->retired))
    DONE(c, E_NOT_READY);
  c->managing = true;
  pthread_mutex_unlock(&c->mu);
  lv_err e = lv_unload(&c->retired);
  LOCK(c);
  c->managing = false;
  DONE(c, e);
}
lv_err lv_cell_close(lv_cell **ptr) {
  if (!ptr || !*ptr)
    return E_INTERNAL;
  if ((*ptr)->governed)
    return E_OWNER_MISMATCH;
  return lv_cell_release_service(ptr);
}
lv_err lv_cell_release_service(lv_cell **ptr) {
  if (!ptr || !*ptr)
    return E_INTERNAL;
  lv_cell *c = *ptr;
  LOCK(c);
  if (c->managing || c->prepared)
    DONE(c, E_NOT_READY);
  c->closing = true;
  for (unsigned i = 0; i < c->nt; i++)
    if (c->tasks[i].id)
      c->tasks[i].end = true;
  refresh(c);
  if (c->status.inflight || c->status.live_tasks) {
    c->status.state = ST_DRAINING;
    DONE(c, E_DRAINING);
  }
  c->status.state = ST_DRAINED;
  c->managing = true;
  pthread_mutex_unlock(&c->mu);
  lv_err e = lv_unload(&c->retired);
  if (e == LV_OK)
    e = lv_unload(&c->active);
  if (e != LV_OK) {
    LOCK(c);
    c->managing = false;
    c->status.state = ST_FAILED;
    DONE(c, e);
  }
  release_cell(c);
  *ptr = NULL;
  return LV_OK;
}

/* One serialized control writer per subsystem; no writer lock across plugin
 * code. The only shared execution state is each service's local policy view. */
#include "runtime/protocol.h"
#include "runtime/loader.h"
#include <stdlib.h>
#include <string.h>
const lv_definition lv_meta_policy = {
    "meta.policy",
    1,
    0,
    1,
    1,
    1,
    {{"authorize", "protocol", LV_VALUE_MAX, 1, false}}};
const lv_definition lv_protocol_policy = {
    "protocol.policy",
    1,
    0,
    1,
    1,
    2,
    {{"compile", "protocol", LV_VALUE_MAX, 8, false}}};
typedef struct {
  lv_cell *cell;
  lv_task_ref ref;
} policy;
typedef struct {
  lv_protocol_info info;
  lv_definition def;
  uint64_t artifact;
  policy plugin;
} entry;
typedef struct {
  lv_cell *cell;
  entry *protocol;
  uint64_t artifact, id, mask, next;
} service;
struct lv_protocols {
  lv_control control;
  uint32_t cap;
  uint64_t serial;
  entry *entries;
  service *services;
  policy manager;
  lv_cell *retired;
  bool closing;
};
lv_err lv_protocols_authority(lv_protocols *s, lv_control t) {
  if (!s || s->closing || s->retired)
    return E_NOT_READY;
  if (s->control.generation != t.generation)
    return E_STALE_HANDLE;
  return s->control.realm == t.realm && s->control.controller == t.controller
             ? LV_OK
             : E_OWNER_MISMATCH;
}
static entry *lookup(lv_protocols *s, uint64_t key) {
  for (unsigned i = 0; i < s->cap; i++)
    if (s->entries[i].info.key == key)
      return s->entries + i;
  return NULL;
}
static bool put(lv_value *v, uint64_t x, size_t n) {
  if (v->len + n > LV_VALUE_MAX)
    return false;
  for (size_t i = 0; i < n; i++)
    v->bytes[v->len++] = (uint8_t)(x >> (8 * i));
  return true;
}
static bool text(lv_value *v, const char *s) {
  size_t n = strlen(s);
  if (!put(v, n, 1) || n + v->len > LV_VALUE_MAX)
    return false;
  memcpy(v->bytes + v->len, s, n);
  v->len += n;
  return true;
}
static lv_err query(policy *p, enum lv_policy_action action, const entry *item,
                    uint64_t artifact, uint64_t *mask) {
  const lv_definition *d = &item->def;
  lv_value in = {0}, out;
  if (!put(&in, action, 1) || !put(&in, p->ref.realm, 8) ||
      !put(&in, item->info.key, 8) || !put(&in, item->info.dependency, 8) ||
      !put(&in, artifact, 8) || !put(&in, d->semantics, 8) ||
      !put(&in, d->major, 4) || !put(&in, d->minor, 4) ||
      !put(&in, d->codec, 4) || !put(&in, d->count, 4) || !text(&in, d->id))
    return E_ARENA_FULL;
  for (unsigned i = 0; i < d->count; i++) {
    const lv_method *m = d->methods + i;
    if (!text(&in, m->name) || !text(&in, m->target) ||
        !put(&in, m->max_in, 4) || !put(&in, m->max_out, 4) ||
        !put(&in, m->mutates, 1))
      return E_ARENA_FULL;
  }
  lv_err e = lv_cell_invoke(p->cell, &p->ref, 1, 0, &in, &out);
  if (e != LV_OK)
    return e;
  if (!mask) {
    if (out.len != 1 || out.bytes[0] > 1)
      return E_UNJUDGED;
    return out.bytes[0] ? LV_OK : E_OUT_OF_SCOPE;
  }
  if (out.len != 8)
    return E_UNJUDGED;
  uint64_t value = 0;
  for (unsigned i = 0; i < 8; i++)
    value |= (uint64_t)out.bytes[i] << (8 * i);
  if (!value || value >> d->count)
    return E_OUT_OF_SCOPE;
  *mask = value;
  return LV_OK;
}
static lv_err discard(lv_protocols *s, lv_cell *cell, lv_err e) {
  if (cell && lv_cell_close(&cell) != LV_OK) {
    s->retired = cell;
    return E_INTERNAL;
  }
  return e;
}
static lv_err build(lv_protocols *s, const lv_definition *d,
                    const lv_source *src, policy *out) {
  if (!src || s->serial == UINT64_MAX)
    return E_TYPE_MISMATCH;
  lv_arena *a = lv_arena_create(4096);
  lv_cs *rights = lv_cs_create(a, 1);
  if (!rights || lv_cs_set(rights, "protocol", 1, "bootstrap") != LV_OK) {
    lv_arena_destroy(a);
    return E_ARENA_FULL;
  }
  uint64_t id = ++s->serial, r = s->control.realm;
  lv_cell_spec spec = {r, id, r, UINT64_MAX, d, rights, *src, 1, 1};
  lv_grant g = {r, id, r, 1, r, 1, UINT64_MAX, UINT64_MAX, rights};
  policy p = {.ref = {r, id, 1, r, 1, 1}};
  lv_plan plan = {.mask = 1};
  lv_err e = lv_cell_create(&spec, &p.cell);
  if (e == LV_OK)
    e = lv_cell_bind(p.cell, &g, 0);
  if (e == LV_OK)
    e = lv_cell_spawn(p.cell, &p.ref, &plan);
  lv_arena_destroy(a);
  if (e != LV_OK)
    return discard(s, p.cell, e);
  *out = p;
  return LV_OK;
}
lv_err lv_protocols_open(lv_control t, const lv_source *src, uint32_t cap,
                         lv_protocols **out) {
  if (!out)
    return E_INTERNAL;
  *out = NULL;
  if (!t.controller || !t.realm || t.generation != 1 || !cap)
    return E_TYPE_MISMATCH;
  lv_protocols *s = calloc(1, sizeof *s);
  if (!s)
    return E_ARENA_FULL;
  s->control = t;
  s->entries = calloc(cap, sizeof(entry));
  s->services = calloc(cap, sizeof(service));
  if (!s->entries || !s->services) {
    free(s->entries);
    free(s->services);
    free(s);
    return E_ARENA_FULL;
  }
  s->cap = cap;
  lv_err e = build(s, &lv_meta_policy, src, &s->manager);
  if (e != LV_OK && !s->retired) {
    free(s->entries);
    free(s->services);
    free(s);
    return e;
  }
  if (e != LV_OK)
    s->closing = true;
  *out = s;
  return e;
}
lv_err lv_protocols_info(lv_protocols *s, uint64_t key, lv_protocol_info *out) {
  if (!s || !key || !out)
    return E_TYPE_MISMATCH;
  entry *p = lookup(s, key);
  if (!p)
    return E_STALE_HANDLE;
  *out = p->info;
  return LV_OK;
}
lv_err lv_protocols_reap(lv_protocols *s) {
  if (!s)
    return E_INTERNAL;
  return s->retired ? lv_cell_close(&s->retired) : LV_OK;
}
/* Propagate all-or-nothing required edges. An inactive chain never provides. */
static void project(lv_protocols *s) {
  for (unsigned i = 0; i < s->cap; i++) {
    entry *p = s->entries + i;
    if (!p->info.key)
      continue;
    entry *u = p;
    while (u && u->plugin.cell && u->info.dependency)
      u = lookup(s, u->info.dependency);
    p->info.active = u && u->plugin.cell;
  }
  for (unsigned i = 0; i < s->cap; i++) {
    service *v = s->services + i;
    if (v->cell)
      lv_cell_policy(v->cell, v->protocol->info.active ? v->mask : 0);
  }
}
static lv_err classify(entry *p, uint64_t artifact, uint64_t *mask) {
  lv_err e = query(&p->plugin, LV_CLASSIFY, p, artifact, mask);
  if (e == LV_OK && (*mask & ~p->info.mask))
    e = E_OUT_OF_SCOPE;
  return e;
}
lv_err lv_protocols_publish(lv_protocols *s, lv_control t, uint64_t key,
                            uint64_t expected, uint64_t dep, uint64_t artifact,
                            const lv_definition *d, const lv_source *src) {
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  if (!key || !artifact || !lv_definition_valid(d))
    return E_TYPE_MISMATCH;
  entry *p = lookup(s, key);
  if (!p)
    p = lookup(s, 0);
  if (!p)
    return E_ARENA_FULL;
  if (expected != p->info.generation || expected == UINT64_MAX)
    return E_STALE_HANDLE;
  if (expected && !lv_definition_equal(&p->def, d))
    return E_TYPE_MISMATCH;
  for (uint64_t k = dep; k;) {
    if (k == key)
      return E_TYPE_MISMATCH;
    entry *u = lookup(s, k);
    if (!u || !u->info.active)
      return E_NOT_READY;
    k = u->info.dependency;
  }
  entry next = {.info = {key, expected + 1, dep, 0, true},
                .def = *d,
                .artifact = artifact};
  e = query(&s->manager, LV_INSTALL, &next, artifact, NULL);
  if (e != LV_OK)
    return e;
  e = build(s, &lv_protocol_policy, src, &next.plugin);
  if (e != LV_OK)
    return e;
  e = query(&next.plugin, LV_INSTALL, &next, artifact, &next.info.mask);
  for (unsigned i = 0; i < s->cap && e == LV_OK; i++) {
    service *v = s->services + i;
    if (v->cell && v->protocol == p)
      e = classify(&next, v->artifact, &v->next);
  }
  if (e != LV_OK)
    return discard(s, next.plugin.cell, e);
  s->retired = p->plugin.cell;
  *p = next;
  for (unsigned i = 0; i < s->cap; i++) {
    service *v = s->services + i;
    if (v->cell && v->protocol == p)
      v->mask = v->next;
  }
  project(s);
  return LV_OK;
}
lv_err lv_protocols_withdraw(lv_protocols *s, lv_control t, uint64_t key,
                             uint64_t gen) {
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  entry *p = lookup(s, key);
  if (!key || !p || !p->plugin.cell || p->info.generation != gen)
    return E_STALE_HANDLE;
  e = query(&s->manager, LV_WITHDRAW, p, p->artifact, NULL);
  if (e != LV_OK)
    return e;
  s->retired = p->plugin.cell;
  p->plugin = (policy){0};
  project(s);
  return LV_OK;
}
lv_err lv_protocols_succeed(lv_protocols *s, lv_control t, uint64_t next,
                            const lv_source *candidate) {
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  if (!next || next == t.controller || t.generation == UINT64_MAX)
    return E_TYPE_MISMATCH;
  entry target = {.def = lv_meta_policy, .info.key = t.controller};
  /* Old manager must authorize before candidate code can even be loaded. */
  e = query(&s->manager, LV_SUCCESSOR, &target, next, NULL);
  if (e != LV_OK)
    return e;
  policy m;
  e = build(s, &lv_meta_policy, candidate, &m);
  if (e != LV_OK)
    return e;
  for (unsigned i = 0; i < s->cap; i++) {
    entry *p = s->entries + i;
    if (!p->plugin.cell)
      continue;
    e = query(&m, LV_INSTALL, p, p->artifact, NULL);
    if (e != LV_OK)
      return discard(s, m.cell, e);
  }
  s->retired = s->manager.cell;
  s->manager = m;
  s->control.controller = next;
  ++s->control.generation;
  return LV_OK;
}
lv_err lv_protocols_attach(lv_protocols *s, lv_control t, uint64_t key,
                           uint64_t artifact, const lv_cell_spec *spec,
                           lv_cell **out) {
  if (!out)
    return E_INTERNAL;
  *out = NULL;
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  entry *p = lookup(s, key);
  if (!key || !p || !p->info.active)
    return E_NOT_READY;
  if (!artifact || !spec || spec->realm != t.realm ||
      !lv_definition_equal(&p->def, spec->definition))
    return E_TYPE_MISMATCH;
  service *slot = NULL;
  for (unsigned i = 0; i < s->cap; i++) {
    service *v = s->services + i;
    if (v->cell && v->id == spec->instance)
      return E_TYPE_MISMATCH;
    if (!v->cell)
      slot = v;
  }
  if (!slot)
    return E_ARENA_FULL;
  uint64_t mask;
  e = classify(p, artifact, &mask);
  if (e != LV_OK)
    return e;
  lv_cell *c = NULL;
  e = lv_cell_create(spec, &c);
  if (e != LV_OK)
    return discard(s, c, e);
  lv_cell_policy(c, mask);
  *slot = (service){c, p, artifact, spec->instance, mask, 0};
  *out = c;
  return LV_OK;
}
lv_err lv_protocols_switch(lv_protocols *s, lv_control t, lv_cell *c,
                           uint64_t gen, uint64_t artifact,
                           const lv_source *src, bool commit) {
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  if (!c || !artifact || !src)
    return E_TYPE_MISMATCH;
  for (unsigned i = 0; i < s->cap; i++) {
    service *v = s->services + i;
    if (v->cell != c)
      continue;
    if (!v->protocol->info.active)
      return E_NOT_READY;
    uint64_t mask;
    e = classify(v->protocol, artifact, &mask);
    if (e != LV_OK)
      return e;
    e = lv_cell_switch_service(c, gen, src, mask, commit);
    if (e == LV_OK && commit) {
      v->mask = mask;
      v->artifact = artifact;
    }
    return e;
  }
  return E_STALE_HANDLE;
}
lv_err lv_protocols_detach(lv_protocols *s, lv_control t, lv_cell **cell) {
  lv_err e = lv_protocols_authority(s, t);
  if (e != LV_OK)
    return e;
  if (!cell || !*cell)
    return E_INTERNAL;
  for (unsigned i = 0; i < s->cap; i++) {
    service *v = s->services + i;
    if (v->cell != *cell)
      continue;
    e = lv_cell_release_service(&v->cell);
    if (e == LV_OK) {
      *cell = NULL;
      *v = (service){0};
    }
    return e;
  }
  return E_STALE_HANDLE;
}
lv_err lv_protocols_close(lv_protocols **ptr) {
  if (!ptr || !*ptr)
    return E_INTERNAL;
  lv_protocols *s = *ptr;
  for (unsigned i = 0; i < s->cap; i++)
    if (s->services[i].cell)
      return E_NOT_READY;
  s->closing = true;
  lv_err e = lv_protocols_reap(s);
  if (e != LV_OK)
    return e;
  /* Retire leaves first, and the governing manager last. */
  for (;;) {
    entry *leaf = NULL;
    for (unsigned i = 0; i < s->cap; i++) {
      entry *p = s->entries + i;
      if (!p->plugin.cell)
        continue;
      bool used = false;
      for (unsigned j = 0; j < s->cap; j++)
        if (s->entries[j].plugin.cell &&
            s->entries[j].info.dependency == p->info.key)
          used = true;
      if (!used) {
        leaf = p;
        break;
      }
    }
    if (!leaf)
      break;
    e = lv_cell_close(&leaf->plugin.cell);
    if (e != LV_OK)
      return e;
  }
  if (s->manager.cell && (e = lv_cell_close(&s->manager.cell)) != LV_OK)
    return e;
  free(s->entries);
  free(s->services);
  free(s);
  *ptr = NULL;
  return LV_OK;
}

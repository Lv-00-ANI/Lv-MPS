#include "../../examples/ledger.h"
#include <Python.h>
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static lv_source native = {LV_NATIVE, LV_LEDGER_SO, NULL};
static lv_source python = {LV_PYTHON, LV_LEDGER_PY, NULL};
static lv_task_ref who = {1, 1, 1, 1, 1, 1};
static lv_grant grant = {1, 1, 1, 1, 1, 1, 50, UINT64_MAX, NULL};
static lv_plan plan = {.mask = 7, .initial.len = 8};
static lv_value seven = {8, {7}}, empty;
static lv_arena *arena;
static lv_cs *rules(uint64_t mask) {
  lv_cs *cs = lv_cs_create(arena, 1);
  assert(cs && lv_cs_set(cs, "ledger", mask, "project") == LV_OK);
  return cs;
}
static lv_cell *create(lv_source src, uint64_t id) {
  lv_cell_spec spec = {1, id, 1, 50, &ledger, rules(7), src, 4, 16};
  lv_cell *c = NULL;
  assert(lv_cell_create(&spec, &c) == LV_OK);
  lv_grant g = grant;
  g.instance = id;
  g.rights = rules(7);
  assert(lv_cell_bind(c, &g, 0) == LV_OK);
  return c;
}
static void exchange(lv_cell *c, lv_source s, uint64_t gen, bool commit) {
  assert(lv_cell_prepare(c, gen, &s) == LV_OK);
  assert(lv_cell_fence(c, gen) == LV_OK);
  assert(lv_cell_decide(c, gen + 1, commit) == LV_OK);
  assert(lv_cell_retire(c) == LV_OK);
}
static void migration(void) {
  lv_cell *a = create(native, 1), *b = create(native, 2);
  lv_task_ref k = {1, 1, 2, 2, 1, 2}, other = {1, 2, 1, 1, 1, 1};
  lv_grant g = {1, 1, 1, 2, 2, 1, 10, UINT64_MAX, rules(8)};
  assert(lv_cell_bind(a, &g, 0) == E_OUT_OF_SCOPE);
  g.rights = rules(1);
  assert(lv_cell_bind(a, &g, 0) == LV_OK);
  lv_plan read_plan = plan;
  read_plan.mask = 1;
  assert(lv_cell_spawn(a, &who, &plan) == LV_OK);
  assert(lv_cell_spawn(a, &k, &plan) == E_OUT_OF_SCOPE);
  assert(lv_cell_spawn(a, &k, &read_plan) == LV_OK);
  assert(lv_cell_spawn(b, &other, &plan) == LV_OK);
  lv_value out = {1, {99}};
  assert(lv_cell_invoke(a, &k, 1, 1, &seven, &out) == E_OUT_OF_SCOPE &&
         out.bytes[0] == 99);
  assert(lv_cell_invoke(b, &who, 1, 1, &seven, &out) == E_STALE_HANDLE);
  assert(lv_cell_invoke(a, &who, 1, 1, &seven, &out) == LV_OK &&
         out.bytes[0] == 7);
  lv_cell_view view;
  assert(lv_cell_status(a, &view) == LV_OK && view.started == 1);
  assert(lv_cell_invoke(b, &other, 1, 0, &empty, &out) == LV_OK &&
         out.bytes[0] == 0);
  exchange(a, python, 1, false);
  exchange(a, python, 3, true);
  assert(lv_runtime_python_shutdown() == E_NOT_READY);
  assert(lv_cell_invoke(a, &who, 3, 1, &seven, &out) == E_STALE_HANDLE);
  assert(lv_cell_invoke(a, &who, 4, 1, &empty, &out) == E_INTERNAL);
  assert(lv_cell_invoke(a, &who, 4, 1, &seven, &out) == LV_OK &&
         out.bytes[0] == 14);
  exchange(a, native, 4, false);
  exchange(a, native, 6, true);
  assert(lv_cell_invoke(a, &who, 7, 0, &empty, &out) == LV_OK &&
         out.bytes[0] == 14);
  assert(lv_cell_status(a, &view) == LV_OK && view.started == 4 &&
         view.used == 3);
  assert(lv_cell_close(&a) == LV_OK && !a);
  assert(lv_cell_close(&b) == LV_OK);
  assert(lv_runtime_python_shutdown() == LV_OK);
}
static void topology(void) {
  lv_cell *a = create(native, 1);
  lv_task_ref x = who;
  lv_plan p = plan;
  p.requires = 42;
  p.provides = 7;
  assert(lv_cell_spawn(a, &x, &p) == LV_OK);
  lv_value out;
  assert(lv_cell_invoke(a, &x, 1, 2, &empty, &out) == E_NOT_READY);
  x.task = 2;
  p.provides = 42;
  p.requires = 7;
  assert(lv_cell_spawn(a, &x, &p) == E_TYPE_MISMATCH);
  p.requires = 0;
  p.initial = seven;
  assert(lv_cell_spawn(a, &x, &p) == LV_OK);
  p = plan;
  p.parent = 2;
  x.task = 3;
  assert(lv_cell_spawn(a, &x, &p) == LV_OK);
  p.parent = 0;
  x.task = 4;
  assert(lv_cell_spawn(a, &x, &p) == LV_OK);
  assert(lv_cell_invoke(a, &who, 1, 2, &empty, &out) == LV_OK &&
         out.bytes[0] == 7);
  x.task = 2;
  assert(lv_cell_stop(a, &x) == LV_OK);
  lv_task_view v;
  assert(lv_cell_task(a, 3, &v) == LV_OK && v.state == ST_DESTROYED);
  assert(lv_cell_task(a, 4, &v) == LV_OK && v.state == ST_READY &&
         v.cycle == 1);
  assert(lv_cell_task(a, 1, &v) == LV_OK && v.state == ST_LOADING &&
         !v.committed);
  x.task = 5;
  p.provides = 42;
  p.initial.bytes[0] = 9;
  assert(lv_cell_spawn(a, &x, &p) == LV_OK);
  assert(lv_cell_task(a, 1, &v) == LV_OK && v.committed == 5 && v.cycle == 2);
  assert(lv_cell_invoke(a, &who, 1, 2, &empty, &out) == LV_OK &&
         out.bytes[0] == 9);
  assert(lv_cell_close(&a) == LV_OK);
}
/* Stop an actual callback at the prepare/revision boundary. */
static pthread_barrier_t barrier;
static lv_err init(void **s) {
  *s = &barrier;
  return LV_OK;
}
static lv_err accept_state(void *s, const lv_value *v) {
  return v->len == 8 ? LV_OK : E_TYPE_MISMATCH;
}
static lv_err fini(void *s) { return s == &barrier ? LV_OK : E_INTERNAL; }
static lv_err pause_call(void *s, uint32_t op, const lv_value *in,
                         const lv_value *state, const lv_value *dep,
                         lv_result *out) {
  pthread_barrier_wait(s);
  pthread_barrier_wait(s);
  out->next = out->output = *in;
  return LV_OK;
}
static void *worker(void *p) {
  lv_value out = {1, {88}};
  assert(lv_cell_invoke(p, &who, 1, 1, &seven, &out) == E_STALE_HANDLE &&
         out.bytes[0] == 88);
  return NULL;
}
static void race(void) {
  lv_value_plugin paused = {LV_VALUE_ABI, &ledger,    init,
                            accept_state, pause_call, fini};
  assert(!pthread_barrier_init(&barrier, NULL, 2));
  lv_cell *a = create((lv_source){LV_STATIC, NULL, &paused}, 1);
  assert(lv_cell_spawn(a, &who, &plan) == LV_OK);
  pthread_t t;
  assert(!pthread_create(&t, NULL, worker, a));
  pthread_barrier_wait(&barrier);
  lv_grant g = grant;
  g.rights = rules(1);
  g.revision = 2;
  assert(lv_cell_bind(a, &g, 1) == LV_OK);
  assert(lv_cell_prepare(a, 1, &native) == LV_OK);
  assert(lv_cell_fence(a, 1) == E_DRAINING);
  lv_cell_view view;
  assert(lv_cell_status(a, &view) == LV_OK && view.inflight == 1);
  lv_value out;
  assert(lv_cell_invoke(a, &who, 1, 1, &seven, &out) == E_DRAINING);
  pthread_barrier_wait(&barrier);
  assert(!pthread_join(t, NULL));
  assert(lv_cell_fence(a, 1) == LV_OK);
  assert(lv_cell_decide(a, 2, false) == LV_OK);
  assert(lv_cell_retire(a) == LV_OK);
  lv_task_ref ref = who;
  ref.revision = 2;
  assert(lv_cell_invoke(a, &ref, 3, 1, &seven, &out) == E_OUT_OF_SCOPE);
  assert(lv_cell_status(a, &view) == LV_OK && view.started == 1 &&
         !view.inflight && !view.used);
  assert(lv_cell_close(&a) == LV_OK);
  assert(!pthread_barrier_destroy(&barrier));
}
int main(void) {
  arena = lv_arena_create(1 << 18);
  assert(arena);
  migration();
  topology();
  race();
  Py_Initialize();
  lv_cell *borrowed = create(python, 9);
  assert(lv_cell_close(&borrowed) == LV_OK);
  assert(lv_runtime_python_shutdown() == LV_OK && Py_IsInitialized());
  assert(!Py_FinalizeEx());
  lv_arena_destroy(arena);
  puts("C/Python commit+abort, isolation, dependency replacement, revoked "
       "in-flight=1, borrowed interpreter OK");
  return (0);
}

#include "../../examples/ledger.h"
#include "runtime/protocol.h"
#include <assert.h>
#include <stdio.h>
static const lv_source manager = {LV_PYTHON, LV_EXAMPLES "/policy.py", NULL};
static const lv_source policy = {LV_PYTHON, LV_EXAMPLES "/ledger_policy.py",
                                 NULL};
static lv_cs *rights;
static lv_cell *deploy(lv_protocols **s, lv_control owner, lv_task_ref ref) {
  lv_cell_spec spec = {
      owner.realm, 1, 1, 100, &ledger, rights, {LV_NATIVE, LV_LEDGER_SO, NULL},
      2,           4};
  lv_cell *c = NULL;
  assert(lv_protocols_open(owner, &manager, 8, s) == LV_OK);
  assert(lv_protocols_attach(*s, owner, 2, 200, &spec, &c) == E_NOT_READY &&
         !c);
  assert(lv_protocols_publish(*s, owner, 1, 0, 0, 97, &ledger, &policy) ==
         E_OUT_OF_SCOPE);
  assert(lv_protocols_publish(*s, owner, 1, 0, 0, 100, &ledger, &policy) ==
         LV_OK);
  assert(lv_protocols_publish(*s, owner, 2, 0, 1, 100, &ledger, &policy) ==
         LV_OK);
  assert(lv_protocols_publish(*s, owner, 1, 1, 2, 100, &ledger, &policy) ==
         E_TYPE_MISMATCH);
  assert(lv_protocols_attach(*s, owner, 2, 202, &spec, &c) == E_OUT_OF_SCOPE &&
         !c);
  assert(lv_protocols_attach(*s, owner, 2, 200, &spec, &c) == LV_OK);
  lv_plan plan = {.mask = 3, .initial.len = 8};
  assert(lv_cell_spawn(c, &ref, &plan) == E_UNJUDGED);
  lv_grant g = {owner.realm, 1, 1, 1, 1, 1, 100, UINT64_MAX, rights};
  assert(lv_cell_bind(c, &g, 0) == LV_OK);
  assert(lv_cell_spawn(c, &ref, &plan) == LV_OK);
  assert(lv_cell_prepare(c, 1, &spec.source) == E_OUT_OF_SCOPE);
  assert(lv_cell_close(&c) == E_OWNER_MISMATCH);
  return c;
}
int main(void) {
  lv_arena *a = lv_arena_create(4096);
  rights = lv_cs_create(a, 1);
  assert(lv_cs_set(rights, "ledger", 3, "project") == LV_OK);
  lv_control t = {1, 11, 1}, u = {2, 11, 1}, next = {1, 12, 2};
  lv_task_ref x = {1, 1, 1, 1, 1, 1}, y = {2, 1, 1, 1, 1, 1};
  lv_protocols *s = NULL, *q = NULL;
  lv_cell *left = deploy(&s, t, x), *right = deploy(&q, u, y);
  lv_value in = {8, {2}}, out;
  assert(lv_cell_invoke(left, &x, 1, 1, &in, &out) == LV_OK &&
         out.bytes[0] == 2);
  assert(lv_protocols_publish(s, t, 2, 1, 1, 101, &ledger, &policy) ==
         E_OUT_OF_SCOPE);
  assert(lv_cell_invoke(left, &x, 1, 1, &in, &out) == LV_OK &&
         out.bytes[0] == 4);
  assert(lv_protocols_publish(s, t, 2, 1, 1, 100, &ledger, &policy) == LV_OK);
  assert(lv_protocols_reap(s) == LV_OK);
  lv_protocol_info info;
  assert(lv_protocols_info(s, 2, &info) == LV_OK && info.active &&
         info.generation == 2);
  assert(lv_protocols_info(q, 2, &info) == LV_OK && info.active &&
         info.generation == 1);
  assert(lv_protocols_succeed(s, t, 99, &manager) == E_OUT_OF_SCOPE);
  assert(lv_protocols_succeed(s, t, 12, &manager) == LV_OK);
  assert(lv_protocols_reap(s) == LV_OK);
  assert(lv_protocols_withdraw(s, t, 1, 1) == E_STALE_HANDLE);
  assert(lv_protocols_withdraw(s, next, 1, 1) == LV_OK);
  assert(lv_protocols_info(s, 2, &info) == LV_OK && !info.active);
  assert(lv_cell_invoke(left, &x, 1, 1, &in, &out) == E_OUT_OF_SCOPE);
  assert(lv_cell_invoke(right, &y, 1, 1, &in, &out) == LV_OK &&
         out.bytes[0] == 2);
  assert(lv_protocols_reap(s) == LV_OK);
  assert(lv_protocols_publish(s, next, 1, 1, 0, 100, &ledger, &policy) ==
         LV_OK);
  assert(lv_cell_invoke(left, &x, 1, 1, &in, &out) == LV_OK &&
         out.bytes[0] == 6);
  lv_source py = {LV_PYTHON, LV_EXAMPLES "/ledger.py", NULL};
  lv_source so = {LV_NATIVE, LV_LEDGER_SO, NULL};
  assert(lv_protocols_switch(s, t, left, 1, 201, &py, true) == E_STALE_HANDLE);
  assert(lv_protocols_switch(s, next, left, 1, 201, &py, true) == LV_OK);
  assert(lv_cell_retire(left) == LV_OK);
  assert(lv_cell_invoke(left, &x, 2, 1, &in, &out) == E_OUT_OF_SCOPE);
  lv_value empty = {0};
  assert(lv_cell_invoke(left, &x, 2, 0, &empty, &out) == LV_OK &&
         out.bytes[0] == 6);
  assert(lv_protocols_switch(s, next, left, 2, 200, &so, false) == LV_OK);
  assert(lv_cell_retire(left) == LV_OK);
  assert(lv_cell_invoke(left, &x, 4, 1, &in, &out) == E_OUT_OF_SCOPE);
  assert(lv_protocols_switch(s, next, left, 4, 200, &so, true) == LV_OK);
  assert(lv_cell_retire(left) == LV_OK);
  assert(lv_cell_invoke(left, &x, 5, 1, &in, &out) == LV_OK &&
         out.bytes[0] == 8);
  assert(lv_protocols_close(&s) == E_NOT_READY);
  assert(lv_protocols_detach(s, next, &left) == LV_OK);
  assert(lv_protocols_detach(q, u, &right) == LV_OK);
  assert(lv_protocols_close(&s) == LV_OK);
  assert(lv_protocols_close(&q) == LV_OK);
  assert(lv_runtime_python_shutdown() == LV_OK);
  lv_arena_destroy(a);
  puts("protocol plugin composition, scoped withdraw, reclassification, "
       "manager succession OK");
  return (0);
}

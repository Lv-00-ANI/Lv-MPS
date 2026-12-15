/* External consumer: run_ledger /absolute/ledger.so /absolute/ledger.py */
#include "ledger.h"
#include <stdio.h>
#define TRY(expr)                                                              \
  do {                                                                         \
    lv_err e = (expr);                                                         \
    if (e != LV_OK) {                                                          \
      fprintf(stderr, "%s: %s\n", #expr, lv_err_name(e));                      \
      goto done;                                                               \
    }                                                                          \
  } while (0)
int main(int argc, char **argv) {
  if (argc != 3)
    return (2);
  lv_arena *a = lv_arena_create(4096);
  lv_cs *rights = lv_cs_create(a, 1);
  lv_cell *c = NULL;
  int rc = 1;
  TRY(lv_cs_set(rights, "ledger", 7, "project"));
  lv_source native = {LV_NATIVE, argv[1], NULL},
            python = {LV_PYTHON, argv[2], NULL};
  lv_cell_spec spec = {1, 1, 1, 100, &ledger, rights, native, 4, 16};
  lv_grant g = {1, 1, 1, 1, 1, 1, 100, UINT64_MAX, rights};
  lv_task_ref ref = {1, 1, 1, 1, 1, 1};
  lv_plan plan = {.mask = 3, .initial.len = 8};
  TRY(lv_cell_create(&spec, &c));
  TRY(lv_cell_bind(c, &g, 0));
  TRY(lv_cell_spawn(c, &ref, &plan));
  lv_value in = {8, {7}}, out;
  for (uint64_t i = 1; i <= 3; i++) {
    TRY(lv_cell_invoke(c, &ref, i, 1, &in, &out));
    printf("%s generation=%llu result=%u\n", i == 2 ? "Python" : "C",
           (unsigned long long)i, out.bytes[0]);
    if (out.len != 8 || out.bytes[0] != i * 7)
      goto done;
    if (i < 3) {
      TRY(lv_cell_prepare(c, i, i == 1 ? &python : &native));
      TRY(lv_cell_fence(c, i));
      TRY(lv_cell_decide(c, i + 1, true));
      TRY(lv_cell_retire(c));
    }
  }
  TRY(lv_cell_stop(c, &ref));
  rc = 0;
done:
  if (c && lv_cell_close(&c) != LV_OK)
    rc = 1;
  if (lv_runtime_python_shutdown() != LV_OK)
    rc = 1;
  lv_arena_destroy(a);
  return rc;
}

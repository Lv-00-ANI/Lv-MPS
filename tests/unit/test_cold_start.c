#include "../../examples/ledger.h"
#include "runtime/recover.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
static const lv_source manager = {LV_PYTHON, LV_EXAMPLES "/policy.py", NULL};
static const lv_source policy = {LV_PYTHON, LV_EXAMPLES "/ledger_policy.py",
                                 NULL};
static const lv_control owner = {1, 11, 1};
static lv_store *open_store(lv_arena *a, const char *root,
                            const lv_store_io **io) {
  lv_store_fs_io *fs;
  lv_store *store;
  assert(lv_store_io_fs_open(a, root, &fs) == LV_OK);
  *io = lv_store_io_fs_face(fs);
  assert(lv_store_open(a, *io, &store) == LV_OK);
  return store;
}
static lv_protocols *boot(void) {
  lv_protocols *s;
  assert(lv_protocols_open(owner, &manager, 2, &s) == LV_OK);
  assert(lv_protocols_publish(s, owner, 1, 0, 0, 100, &ledger, &policy) ==
         LV_OK);
  return s;
}
int main(void) {
  char root[] = "/tmp/lv-cold-XXXXXX";
  assert(mkdtemp(root));
  lv_store_instance pin = {.id = "worker", .type_id = 7, .type_version = 1};
  lv_arena *a = lv_arena_create(8u << 20);
  const lv_store_io *io;
  lv_store *store = open_store(a, root, &io);
  const char *keys[] = {"ledger"};
  uint64_t masks[] = {3};
  lv_store_snap_layer layer = {"project", keys, masks, 1};
  assert(lv_store_snapshot_put_layers(store, a, &layer, 1, pin.snapshot_hash) ==
         LV_OK);
  assert(lv_store_instance_put(store, &pin) == LV_OK);
  lv_store_close(store);
  lv_arena_reset(a);
  lv_cell_spec spec = {
      1, 41, 1, 10, &ledger, NULL, {LV_NATIVE, LV_LEDGER_SO, NULL}, 1, 1};
  lv_plan plan = {.mask = 3, .initial.len = 8};
  lv_task_ref r = {1, 41, 1, 1, 1, 1};
  lv_grant g = {1, 41, 1, 1, 1, 1, 10, UINT64_MAX, NULL};
  lv_cell *cell = NULL;
  lv_start_report report;
  lv_value input = {8, {23}}, out;
  pid_t pid = fork();
  assert(pid >= 0);
  if (!pid) {
    store = open_store(a, root, &io);
    lv_protocols *s = boot();
    assert(lv_protocols_restore(s, owner, 1, 200, store, &pin, &spec,
                                LV_COLD_START, &report, &cell) == LV_OK &&
           report.rebuilt);
    lv_cs *rights = lv_cs_create(a, 1);
    assert(lv_cs_set(rights, "ledger", 3, "task") == LV_OK);
    g.rights = rights;
    assert(lv_cell_bind(cell, &g, 0) == LV_OK);
    assert(lv_cell_spawn(cell, &r, &plan) == LV_OK);
    assert(lv_cell_invoke(cell, &r, 1, 1, &input, &out) == LV_OK &&
           out.bytes[0] == 23);
    _exit(77); /* fail-stop before task cleanup */
  }
  int status;
  assert(waitpid(pid, &status, 0) == pid && WIFEXITED(status) &&
         WEXITSTATUS(status) == 77);
  int fd = open(root, O_DIRECTORY | O_RDONLY);
  assert(fd >= 0);
  assert(!unlinkat(fd, "cache/worker", 0));
  store = open_store(a, root, &io);
  lv_protocols *s = boot();
  spec.instance = 42;
  assert(lv_protocols_restore(s, owner, 1, 200, store, &pin, &spec,
                              LV_VERIFY_MIGRATION, &report,
                              &cell) == E_STALE_HANDLE &&
         !cell);
  assert(lv_protocols_restore(s, owner, 1, 200, store, &pin, &spec,
                              LV_COLD_START, &report, &cell) == LV_OK &&
         report.rebuilt);
  assert(lv_cell_invoke(cell, &r, 1, 1, &input, &out) == E_STALE_HANDLE);
  r.instance = 42;
  assert(lv_cell_spawn(cell, &r, &plan) == E_UNJUDGED);
  lv_cs *wide = lv_cs_create(a, 1);
  assert(lv_cs_set(wide, "ledger", 7, "fresh") == LV_OK);
  g.instance = 42;
  g.rights = wide;
  assert(lv_cell_bind(cell, &g, 0) == E_OUT_OF_SCOPE);
  lv_cs *fresh = lv_cs_create(a, 1);
  assert(lv_cs_set(fresh, "ledger", 3, "fresh") == LV_OK);
  g.rights = fresh;
  assert(lv_cell_bind(cell, &g, 0) == LV_OK);
  assert(lv_cell_spawn(cell, &r, &plan) == LV_OK);
  assert(lv_cell_invoke(cell, &r, 1, 1, &input, &out) == LV_OK &&
         out.bytes[0] == 23);
  assert(lv_protocols_detach(s, owner, &cell) == LV_OK);
  assert(io->write(io->self, "cache/worker", input.bytes, 8) == LV_OK);
  assert(lv_protocols_restore(s, owner, 1, 200, store, &pin, &spec,
                              LV_COLD_START, &report, &cell) == E_INTERNAL &&
         report.diff.first_diff == 0 && !cell);
  assert(lv_protocols_close(&s) == LV_OK);
  assert(lv_runtime_python_shutdown() == LV_OK);
  lv_store_close(store);
  lv_arena_destroy(a);
  char path[64];
  snprintf(path, sizeof path, "types-snapshot/%s", pin.snapshot_hash);
  assert(!unlinkat(fd, path, 0) && !unlinkat(fd, "cache/worker", 0) &&
         !unlinkat(fd, "instances/worker", 0));
  assert(!unlinkat(fd, "types-snapshot", AT_REMOVEDIR) &&
         !unlinkat(fd, "cache", AT_REMOVEDIR) &&
         !unlinkat(fd, "instances", AT_REMOVEDIR));
  close(fd);
  assert(!rmdir(root));
  puts("fail-stop: cold start rebuilt Cp, no old grants, corrupt cache "
       "quarantined");
  return (0);
}

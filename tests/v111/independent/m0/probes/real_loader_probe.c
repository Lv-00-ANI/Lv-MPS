/* M0-P15 real-ABI kernel plugin loader probe (synthetic .so fixtures).
 *
 * Public headers only: <lvmps/kernel/{plugin,cell,fault,gate,mechanism,fixed_point}.h>.
 * Independent oracle: O5 public-contract note + O8 (loader/Stage-0); M0 exit
 * "synthetic kernel plugin load/failure cleanup". No implementation internals.
 * Boot/Stage-0 selection (A0/A1-A3) is reported separately as pending m0-boot.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include "probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static _Alignas(64) unsigned char g_store[8 << 20];

static const char *fixture_dir(void) {
  const char *e = getenv("LVMPS_V111_FIXTURE_DIR");
  if (e && e[0]) return e;
#ifdef LVMPS_V111_FIXTURE_DIR
  return LVMPS_V111_FIXTURE_DIR;
#else
  return "/var/tmp/lv-mps-m0v/real/build/v111/tests/fixtures";
#endif
}

static void fixture_path(char *out, size_t n, const char *name) {
  snprintf(out, n, "%s/%s", fixture_dir(), name);
}

static int trace_count(const char *path, const char *needle) {
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  char line[256];
  int c = 0;
  while (fgets(line, sizeof(line), f)) {
    if (strstr(line, needle)) c++;
  }
  fclose(f);
  return c;
}

static void spec_default(lv_plugin_load_spec *s) {
  memset(s, 0, sizeof(*s));
  s->expected_id = NULL;
  s->expected_id_hash = 0;
  s->expected_version = 0;
  s->role = LV_PLUGIN_ROLE_KERNEL;
  s->cell_max_inflight = 2;
  s->cell_quota_units = 100;
  s->flags = 0;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P15", argc, argv);
  char trace[128];
  snprintf(trace, sizeof(trace), "/tmp/lvmps-m0v-loader-trace-%ld", (long)getpid());
  unlink(trace);
  (void)setenv("LVMPS_TEST_TRACE", trace, 1);
  (void)setenv("LVMPS_V111_FIXTURE_DIR", fixture_dir(), 1);

  lv_arena *arena = NULL;
  lv_handle_table *handles = NULL;
  lv_cell_core *cells = NULL;
  lv_plugin_loader *loader = NULL;
  lv_err ar = lvmps_arena_create(g_store, sizeof(g_store), &arena);
  lv_handle_config hcfg;
  memset(&hcfg, 0, sizeof(hcfg));
  hcfg.issuance_domain = 31; hcfg.boot_generation = lvmps_boot_generation();
  hcfg.pool_epoch = 7; hcfg.capacity = 64;
  lv_err hc = ar == LV_OK ? lvmps_handle_table_create(arena, &hcfg, &handles) : ar;
  lv_cell_core_config ccfg;
  memset(&ccfg, 0, sizeof(ccfg));
  ccfg.arena = arena; ccfg.realm = 41; ccfg.max_cells = 16;
  lv_err cc = hc == LV_OK ? lvmps_cell_core_create(&ccfg, &cells) : hc;
  lv_mechanism_table mech;
  memset(&mech, 0, sizeof(mech));
  mech.api_version = LVMPS_MECHANISM_API_VERSION;
  mech.struct_size = sizeof(mech);
  mech.capability_mask = 0;
  lv_plugin_loader_config lcfg;
  memset(&lcfg, 0, sizeof(lcfg));
  lcfg.arena = arena; lcfg.cells = cells; lcfg.handles = handles;
  lcfg.mechanisms = &mech; lcfg.issuance_domain = 31; lcfg.max_plugins = 8;
  lv_err lc = cc == LV_OK ? lvmps_plugin_loader_create(&lcfg, &loader) : cc;
  probe_check(&r, "L0_setup", ar == LV_OK && hc == LV_OK && cc == LV_OK && lc == LV_OK,
              "arena=%s handles=%s cells=%s loader=%s fixture_dir=%s",
              lvmps_err_name(ar), lvmps_err_name(hc), lvmps_err_name(cc),
              lvmps_err_name(lc), fixture_dir());
  if (lc != LV_OK) return probe_run_finish(&r);

  lv_plugin_load_spec spec;
  lv_plugin_load_record rec_ok, rec_alt, rec_fail, rec_bad, rec_noentry, rec_dup;
  lv_diag diag;
  char path[512];
  uint32_t count = 0;

  /* L1: positive load: record identity, ACTIVE cell READY, trace init */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_ok.so");
    memset(&rec_ok, 0, sizeof(rec_ok));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_ok, &diag);
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    lv_err cg = err == LV_OK ? lvmps_cell_core_get(cells, &rec_ok.cell, &ci) : err;
    lvmps_plugin_loader_count(loader, &count);
    lv_plugin_load_record got;
    memset(&got, 0, sizeof(got));
    lv_err gg = err == LV_OK ? lvmps_plugin_loader_get(loader, rec_ok.load_id, &got) : err;
    int ok = err == LV_OK && rec_ok.load_id != 0 && lvmps_cell_id_valid(rec_ok.cell) &&
             rec_ok.plugin_id != NULL && strcmp(rec_ok.plugin_id, "kplug.test.ok") == 0 &&
             rec_ok.plugin_id_hash == lvmps_fnv1a64("kplug.test.ok", strlen("kplug.test.ok")) &&
             rec_ok.plugin_version == 1 && rec_ok.kind == LV_KPLUG_KIND_GENERIC &&
             rec_ok.state == LV_PLUGIN_ACTIVE && rec_ok.flags == LV_PLUGIN_RECORD_NONE &&
             rec_ok.last_error == LV_OK && rec_ok.reason == LV_REASON_NONE &&
             cg == LV_OK && ci.state == LV_CELL_READY && ci.mode == LV_MODE_RESTRICTED &&
             ci.max_inflight == 2 && ci.quota_units == 100 && ci.in_flight == 0 &&
             ci.reserved_units == 0 && ci.parent.realm == 0 && count == 1 &&
             gg == LV_OK && got.load_id == rec_ok.load_id && got.state == LV_PLUGIN_ACTIVE &&
             trace_count(trace, "init:ok") == 1 && trace_count(trace, "fini:ok") == 0;
    probe_check(&r, "L1_load_ok_record_cell", ok,
                "load=%s id=%llu pid=%s state=%u cell_state=%u count=%u trace_init_ok=%d",
                lvmps_err_name(err), (unsigned long long)rec_ok.load_id,
                rec_ok.plugin_id ? rec_ok.plugin_id : "(null)", rec_ok.state,
                ci.state, count, (int)trace_count(trace, "init:ok"));
  }

  /* L2: second plugin; count/list; different load ids */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_ok_alt.so");
    memset(&rec_alt, 0, sizeof(rec_alt));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_alt, &diag);
    lvmps_plugin_loader_count(loader, &count);
    int ok = err == LV_OK && rec_alt.load_id != 0 && rec_alt.load_id != rec_ok.load_id &&
             rec_alt.plugin_id && strcmp(rec_alt.plugin_id, "kplug.test.alt") == 0 &&
             rec_alt.plugin_version == 2 && rec_alt.state == LV_PLUGIN_ACTIVE &&
             count == 2;
    probe_check(&r, "L2_second_plugin_list", ok,
                "load=%s id2=%llu pid=%s version=%u count=%u",
                lvmps_err_name(err), (unsigned long long)rec_alt.load_id,
                rec_alt.plugin_id ? rec_alt.plugin_id : "(null)", rec_alt.plugin_version,
                count);
  }

  /* L3: init failure => error, FAILED record, fini called, cell destroyed,
   * no active/child residue, later load works. */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_init_fail.so");
    memset(&rec_fail, 0, sizeof(rec_fail));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_fail, &diag);
    lvmps_plugin_loader_count(loader, &count);
    lv_plugin_load_record got;
    memset(&got, 0, sizeof(got));
    lv_err gg = lvmps_plugin_loader_get(loader, rec_fail.load_id, &got);
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    lv_err cg = lvmps_cell_core_get(cells, &rec_fail.cell, &ci);
    int cell_gone = (cg == LV_E_STALE_HANDLE) || (cg == LV_OK && ci.state == LV_CELL_DESTROYED);
    int fini_called = trace_count(trace, "fini:after-init-fail") == 1;
    int init_called = trace_count(trace, "init:fail") == 1;
    int ok = err == LV_E_NOT_READY && rec_fail.load_id != 0 &&
             rec_fail.plugin_id && strcmp(rec_fail.plugin_id, "kplug.test.reuse") == 0 &&
             rec_fail.state == LV_PLUGIN_FAILED && rec_fail.last_error == LV_E_NOT_READY &&
             gg == LV_OK && got.state == LV_PLUGIN_FAILED && cell_gone && fini_called &&
             init_called && count == 3;
    probe_check(&r, "L3_init_failure_cleanup", ok,
                "load=%s id=%llu state=%u last_err=%s fini_called=%d init_called=%d cell_gone=%d count=%u",
                lvmps_err_name(err), (unsigned long long)rec_fail.load_id, rec_fail.state,
                lvmps_err_name(rec_fail.last_error), fini_called, init_called, cell_gone,
                count);
  }

  /* L4: ABI mismatch rejected before ACTIVE; FAILED record; no child residue */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_bad_abi.so");
    memset(&rec_bad, 0, sizeof(rec_bad));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_bad, &diag);
    lvmps_plugin_loader_count(loader, &count);
    int ok = err == LV_E_TYPE_MISMATCH && rec_bad.state == LV_PLUGIN_FAILED &&
             rec_bad.last_error == LV_E_TYPE_MISMATCH && count == 4;
    probe_check(&r, "L4_bad_abi_rejected", ok,
                "load=%s state=%u last_err=%s count=%u",
                lvmps_err_name(err), rec_bad.state, lvmps_err_name(rec_bad.last_error),
                count);
  }

  /* L5: missing entry symbol rejected; no ACTIVE/child residue */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_no_entry.so");
    memset(&rec_noentry, 0, sizeof(rec_noentry));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_noentry, &diag);
    lvmps_plugin_loader_count(loader, &count);
    int ok = err != LV_OK && err != LV_E_STALE_HANDLE &&
             rec_noentry.state == LV_PLUGIN_FAILED && rec_noentry.last_error == err &&
             count == 5;
    probe_check(&r, "L5_missing_entry_rejected", ok,
                "load=%s state=%u last_err=%s count=%u",
                lvmps_err_name(err), rec_noentry.state, lvmps_err_name(rec_noentry.last_error),
                count);
  }

  /* L6: duplicate ACTIVE plugin id rejected; first stays ACTIVE, no extra cell */
  {
    spec_default(&spec);
    fixture_path(path, sizeof(path), "loader_ok_dup.so");
    memset(&rec_dup, 0, sizeof(rec_dup));
    lv_err err = lvmps_plugin_loader_load(loader, path, &spec, &rec_dup, &diag);
    lvmps_plugin_loader_count(loader, &count);
    lv_plugin_load_record got;
    memset(&got, 0, sizeof(got));
    lv_err gg = lvmps_plugin_loader_get(loader, rec_ok.load_id, &got);
    int ok = err == LV_E_TYPE_MISMATCH && rec_dup.state == LV_PLUGIN_FAILED &&
             rec_dup.last_error == LV_E_TYPE_MISMATCH && gg == LV_OK &&
             got.state == LV_PLUGIN_ACTIVE && count == 6;
    probe_check(&r, "L6_duplicate_active_id_rejected", ok,
                "load=%s state=%u first_still_active=%d count=%u",
                lvmps_err_name(err), rec_dup.state, got.state == LV_PLUGIN_ACTIVE,
                count);
  }

  /* L7: unload ACTIVE => UNLOADED, cell gone, count record kept; unknown id rejected */
  {
    lv_diag d2;
    lv_err un = lvmps_plugin_loader_unload(loader, rec_alt.load_id, &d2);
    lv_plugin_load_record got;
    memset(&got, 0, sizeof(got));
    lv_err gg = lvmps_plugin_loader_get(loader, rec_alt.load_id, &got);
    lv_cell_info ci;
    memset(&ci, 0, sizeof(ci));
    lv_err cg = lvmps_cell_core_get(cells, &rec_alt.cell, &ci);
    int cell_gone = (cg == LV_E_STALE_HANDLE) || (cg == LV_OK && ci.state == LV_CELL_DESTROYED);
    lv_err unknown = lvmps_plugin_loader_unload(loader, rec_alt.load_id + 777u, &d2);
    lv_err again = lvmps_plugin_loader_unload(loader, rec_alt.load_id, &d2);
    lvmps_plugin_loader_count(loader, &count);
    int ok = un == LV_OK && gg == LV_OK && got.state == LV_PLUGIN_UNLOADED &&
             cell_gone && count == 6 &&
             unknown == LV_E_STALE_HANDLE && again != LV_OK;
    probe_check(&r, "L7_unload_and_unknown", ok,
                "unload=%s state=%u cell_gone=%d count=%u unknown=%s again=%s",
                lvmps_err_name(un), got.state, cell_gone, count,
                lvmps_err_name(unknown), lvmps_err_name(again));
  }

  /* L8: user role rejected (M0 kernel only); expected id mismatch rejected */
  {
    spec_default(&spec);
    spec.role = LV_PLUGIN_ROLE_USER;
    fixture_path(path, sizeof(path), "loader_ok.so");
    lv_plugin_load_record ur;
    memset(&ur, 0, sizeof(ur));
    lv_err user_err = lvmps_plugin_loader_load(loader, path, &spec, &ur, &diag);
    spec_default(&spec);
    spec.expected_id = "kplug.test.alt";
    spec.expected_id_hash = lvmps_fnv1a64("kplug.test.alt", 13);
    lv_plugin_load_record mm;
    memset(&mm, 0, sizeof(mm));
    lv_err mismatch = lvmps_plugin_loader_load(loader, path, &spec, &mm, &diag);
    lvmps_plugin_loader_count(loader, &count);
    int ok = user_err == LV_E_OUT_OF_SCOPE && mismatch == LV_E_TYPE_MISMATCH &&
             mm.state == LV_PLUGIN_FAILED && mm.last_error == LV_E_TYPE_MISMATCH;
    probe_check(&r, "L8_role_and_expected_id", ok,
                "user_role=%s expected_id_mismatch=%s state=%u last_err=%s count=%u",
                lvmps_err_name(user_err), lvmps_err_name(mismatch), mm.state,
                lvmps_err_name(mm.last_error), count);
  }

  /* L9: loader record capacity (including failed records) => E_POOL_FULL, no record */
  {
    lv_plugin_loader *small = NULL;
    lv_plugin_loader_config sc = lcfg;
    sc.max_plugins = 2;
    lv_err sc_err = lvmps_plugin_loader_create(&sc, &small);
    lv_plugin_load_record r1, r2, r3;
    memset(&r1, 0, sizeof(r1)); memset(&r2, 0, sizeof(r2)); memset(&r3, 0, sizeof(r3));
    spec_default(&spec);
    char p1[512], p2[512], p3[512];
    fixture_path(p1, sizeof(p1), "loader_ok.so");
    fixture_path(p2, sizeof(p2), "loader_ok_alt.so");
    fixture_path(p3, sizeof(p3), "loader_ok_dup.so");
    lv_err e1 = sc_err == LV_OK ? lvmps_plugin_loader_load(small, p1, &spec, &r1, &diag) : sc_err;
    lv_err e2 = e1 == LV_OK ? lvmps_plugin_loader_load(small, p2, &spec, &r2, &diag) : e1;
    lv_err e3 = e2 == LV_OK ? lvmps_plugin_loader_load(small, p3, &spec, &r3, &diag) : e2;
    uint32_t scount = 0;
    if (small) lvmps_plugin_loader_count(small, &scount);
    int ok = sc_err == LV_OK && e1 == LV_OK && e2 == LV_OK && e3 == LV_E_POOL_FULL &&
             r3.load_id == 0 && scount == 2;
    probe_check(&r, "L9_record_capacity_pool_full", ok,
                "create=%s load=%s/%s/%s count=%u third_id=%llu",
                lvmps_err_name(sc_err), lvmps_err_name(e1), lvmps_err_name(e2),
                lvmps_err_name(e3), scount, (unsigned long long)r3.load_id);
  }

  unlink(trace);
  return probe_run_finish(&r);
}
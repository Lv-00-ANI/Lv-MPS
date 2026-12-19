#include "probe_common.h"

#include <string.h>

static int find_state(const probe_api *api, probe_loader *l, const char *id,
                      probe_plugin_info *out) {
  memset(out, 0, sizeof(*out));
  return api->loader.loader_get_by_id(l, id, out) == PROBE_OK;
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P05", argc, argv);
  const probe_api *api = probe_api_get();
  const probe_loader_api *L = &api->loader;
  if (strstr(r.backend, "real") != NULL) {
    probe_blocked_case(&r, "L0_real_backend_uses_P15",
                       "real ABI loader (load_id records, FAILED tombstones, fixtures) is verified by direct public-ABI probe M0-P15; this abstract-port loader is model-only (replacement is M3/M6c)");
    return probe_run_finish(&r);
  }
  const uint32_t FAIL = PROBE_PLUGIN_FAIL_INIT;
  const uint32_t BAD_ABI = PROBE_PLUGIN_BAD_ABI;
  const uint32_t NO_META = PROBE_PLUGIN_NO_METADATA;
  const uint32_t REPLACE = PROBE_PLUGIN_REPLACE;

  /* L1: positive load records identity + cell generation */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc lrc = crc == PROBE_OK ? L->loader_load(l, "fixtures/ok.so", "kplug.probe.ok", "1.0.0", "v1", 0) : crc;
    probe_rc grc = lrc == PROBE_OK ? L->loader_get_by_id(l, "kplug.probe.ok", &pi) : lrc;
    int ok = crc == PROBE_OK && lrc == PROBE_OK && L->loader_count(l) == 1 &&
             grc == PROBE_OK && pi.state == 1 && pi.cell_generation != 0 &&
             strcmp(pi.id, "kplug.probe.ok") == 0 && strcmp(pi.version, "1.0.0") == 0 &&
             strcmp(pi.abi, "v1") == 0;
    probe_check(&r, "L1_positive_load", ok,
                "load=%s count=%zu state=%u cell_gen=%llu id=%s version=%s abi=%s",
                probe_rc_str(lrc), L->loader_count(l), pi.state,
                (unsigned long long)pi.cell_generation, pi.id, pi.version, pi.abi);
    L->loader_destroy(l);
  }

  /* L2: multiple plugins, list matches loaded set/order */
  {
    probe_loader *l = NULL;
    probe_plugin_info p0, p1;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "a.so", "kplug.probe.a", "1.0.0", "v1", 0) : crc;
    probe_rc l2 = L->loader_load(l, "b.so", "kplug.probe.b", "1.0.0", "v1", 0);
    probe_rc g0 = L->loader_get(l, 0, &p0);
    probe_rc g1 = L->loader_get(l, 1, &p1);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && l2 == PROBE_OK &&
             L->loader_count(l) == 2 && g0 == PROBE_OK && g1 == PROBE_OK &&
             strcmp(p0.id, "kplug.probe.a") == 0 && strcmp(p1.id, "kplug.probe.b") == 0 &&
             p0.state == 1 && p1.state == 1;
    probe_check(&r, "L2_multi_plugin_list", ok, "count=%zu ids=%s,%s",
                L->loader_count(l), p0.id, p1.id);
    L->loader_destroy(l);
  }

  /* L3: init failure => no half-registered entry; later load works */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "ok.so", "kplug.probe.ok1", "1.0.0", "v1", 0) : crc;
    probe_rc bad = L->loader_load(l, "fail.so", "kplug.probe.fail", "1.0.0", "v1", FAIL);
    size_t cnt = L->loader_count(l);
    int found = find_state(api, l, "kplug.probe.fail", &pi);
    probe_rc l3 = L->loader_load(l, "ok2.so", "kplug.probe.ok2", "1.0.0", "v1", 0);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && bad != PROBE_OK && bad != PROBE_EABI &&
             cnt == 1 && !found && l3 == PROBE_OK && L->loader_count(l) == 2;
    probe_check(&r, "L3_init_failure_cleanup", ok,
                "load=%s fail_init=%s count_after_fail=%zu half_entry_found=%d later_load=%s count=%zu",
                probe_rc_str(l1), probe_rc_str(bad), cnt, found, probe_rc_str(l3),
                L->loader_count(l));
    L->loader_destroy(l);
  }

  /* L4: ABI mismatch rejected, no residue, existing unaffected */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "ok.so", "kplug.probe.ok", "1.0.0", "v1", 0) : crc;
    probe_rc bad = L->loader_load(l, "badabi.so", "kplug.probe.badabi", "1.0.0", "v9", BAD_ABI);
    size_t cnt = L->loader_count(l);
    int found_bad = find_state(api, l, "kplug.probe.badabi", &pi);
    int found_ok = find_state(api, l, "kplug.probe.ok", &pi);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && bad == PROBE_EABI &&
             cnt == 1 && !found_bad && found_ok && pi.state == 1;
    probe_check(&r, "L4_abi_mismatch_rejected", ok,
                "bad_abi=%s count=%zu bad_found=%d ok_found=%d",
                probe_rc_str(bad), cnt, found_bad, found_ok);
    L->loader_destroy(l);
  }

  /* L5: missing metadata rejected */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc bad = crc == PROBE_OK ? L->loader_load(l, "nometa.so", "", "", "", NO_META) : crc;
    int found = find_state(api, l, "unnamed", &pi);
    int ok = crc == PROBE_OK && bad != PROBE_OK && L->loader_count(l) == 0 && !found;
    probe_check(&r, "L5_missing_metadata_rejected", ok,
                "bad_meta=%s count=%zu found=%d", probe_rc_str(bad),
                L->loader_count(l), found);
    L->loader_destroy(l);
  }

  /* L6: duplicate id without replace rejected; original intact */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "a.so", "kplug.probe.x", "1.0.0", "v1", 0) : crc;
    probe_rc dup = L->loader_load(l, "b.so", "kplug.probe.x", "2.0.0", "v1", 0);
    probe_rc grc = L->loader_get_by_id(l, "kplug.probe.x", &pi);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && dup != PROBE_OK &&
             L->loader_count(l) == 1 && grc == PROBE_OK &&
             strcmp(pi.version, "1.0.0") == 0 && pi.state == 1;
    probe_check(&r, "L6_duplicate_id_rejected", ok,
                "dup=%s count=%zu version=%s", probe_rc_str(dup),
                L->loader_count(l), pi.version);
    L->loader_destroy(l);
  }

  /* L7: unload removes; unknown unload not-found */
  {
    probe_loader *l = NULL;
    probe_plugin_info pi;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "a.so", "kplug.probe.x", "1.0.0", "v1", 0) : crc;
    probe_rc l2 = L->loader_load(l, "b.so", "kplug.probe.y", "1.0.0", "v1", 0);
    probe_rc un1 = L->loader_unload(l, "kplug.probe.x");
    int found_x = find_state(api, l, "kplug.probe.x", &pi);
    int found_y = find_state(api, l, "kplug.probe.y", &pi);
    probe_rc un_unknown = L->loader_unload(l, "kplug.probe.nope");
    int ok = crc == PROBE_OK && l1 == PROBE_OK && l2 == PROBE_OK && un1 == PROBE_OK &&
             L->loader_count(l) == 1 && !found_x && found_y &&
             un_unknown == PROBE_ENOTFOUND;
    probe_check(&r, "L7_unload", ok,
                "unload=%s count=%zu found_x=%d found_y=%d unknown=%s",
                probe_rc_str(un1), L->loader_count(l), found_x, found_y,
                probe_rc_str(un_unknown));
    L->loader_destroy(l);
  }

  /* L8: reload after unload succeeds with new cell generation */
  {
    probe_loader *l = NULL;
    probe_plugin_info p1, p2;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "a.so", "kplug.probe.x", "1.0.0", "v1", 0) : crc;
    probe_rc g1 = L->loader_get_by_id(l, "kplug.probe.x", &p1);
    probe_rc un = L->loader_unload(l, "kplug.probe.x");
    probe_rc l2 = L->loader_load(l, "a2.so", "kplug.probe.x", "1.1.0", "v1", 0);
    probe_rc g2 = L->loader_get_by_id(l, "kplug.probe.x", &p2);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && g1 == PROBE_OK && un == PROBE_OK &&
             l2 == PROBE_OK && g2 == PROBE_OK && L->loader_count(l) == 1 &&
             strcmp(p2.version, "1.1.0") == 0 && p2.cell_generation > p1.cell_generation;
    probe_check(&r, "L8_reload_after_unload", ok,
                "unload=%s reload=%s gen=%llu->%llu version=%s",
                probe_rc_str(un), probe_rc_str(l2),
                (unsigned long long)p1.cell_generation,
                (unsigned long long)p2.cell_generation, p2.version);
    L->loader_destroy(l);
  }

  /* L9: failed replace keeps old generation; later successful replace takes over */
  {
    probe_loader *l = NULL;
    probe_plugin_info p1, p2, p3;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "x1.so", "kplug.probe.x", "1.0.0", "v1", 0) : crc;
    probe_rc g1 = L->loader_get_by_id(l, "kplug.probe.x", &p1);
    probe_rc fail = L->loader_load(l, "x2.so", "kplug.probe.x", "2.0.0", "v1", FAIL | REPLACE);
    probe_rc g2 = L->loader_get_by_id(l, "kplug.probe.x", &p2);
    probe_rc rep = L->loader_load(l, "x2.so", "kplug.probe.x", "2.0.0", "v1", REPLACE);
    probe_rc g3 = L->loader_get_by_id(l, "kplug.probe.x", &p3);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && g1 == PROBE_OK && fail != PROBE_OK &&
             g2 == PROBE_OK && strcmp(p2.version, "1.0.0") == 0 && p2.state == 1 &&
             rep == PROBE_OK && g3 == PROBE_OK && strcmp(p3.version, "2.0.0") == 0 &&
             p3.state == 1 && L->loader_count(l) == 1;
    probe_check(&r, "L9_failed_replace_keeps_old", ok,
                "fail=%s after_fail_version=%s state=%u replace=%s version=%s count=%zu",
                probe_rc_str(fail), p2.version, p2.state, probe_rc_str(rep),
                p3.version, L->loader_count(l));
    L->loader_destroy(l);
  }

  /* L10: failed load leaves no active cell/half-state, next load unaffected */
  {
    probe_loader *l = NULL;
    probe_plugin_info pa, pc;
    probe_rc crc = L->loader_create("/tmp", &l);
    probe_rc l1 = crc == PROBE_OK ? L->loader_load(l, "a.so", "kplug.probe.a", "1.0.0", "v1", 0) : crc;
    probe_rc g1 = L->loader_get_by_id(l, "kplug.probe.a", &pa);
    probe_rc fail = L->loader_load(l, "f.so", "kplug.probe.f", "1.0.0", "v1", FAIL);
    probe_rc l3 = L->loader_load(l, "c.so", "kplug.probe.c", "1.0.0", "v1", 0);
    probe_rc g3 = L->loader_get_by_id(l, "kplug.probe.c", &pc);
    probe_plugin_info pf;
    int found_f = find_state(api, l, "kplug.probe.f", &pf);
    int ok = crc == PROBE_OK && l1 == PROBE_OK && g1 == PROBE_OK && fail != PROBE_OK &&
             l3 == PROBE_OK && g3 == PROBE_OK && L->loader_count(l) == 2 &&
             !found_f && pc.cell_generation > pa.cell_generation;
    probe_check(&r, "L10_failed_load_cell_cleanup", ok,
                "fail=%s count=%zu found_failed=%d cell_gen=%llu->%llu",
                probe_rc_str(fail), L->loader_count(l), found_f,
                (unsigned long long)pa.cell_generation,
                (unsigned long long)pc.cell_generation);
    L->loader_destroy(l);
  }

  return probe_run_finish(&r);
}
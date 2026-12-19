/* M0-P16 real-ABI Stage-0 boot / A0 probe.
 *
 * Public headers only: <lvmps/kernel/{boot,image,plugin,cell,fault,fixed_point,mechanism}.h>.
 * Independent oracle: O5 public-contract note (Stage-0 boot A0) + image.h /
 * boot.h contracts + D13 v1.11 5.3/5.6: selects only the operator trusted
 * commit; dev unsigned vs release signed-reference consistency (signature is
 * NOT verified); A0 loadable checks (artifacts/digests) only and A1-A3 never
 * claimed; initial material loaded through the real kernel loader; failed
 * initial load cleans previously loaded initial plugins and marks FAILED;
 * abort pre-commit unloads initial material; post-commit abort rejected and
 * committed plugins stay ACTIVE.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include "probe_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static _Alignas(64) unsigned char g_store[16 << 20];
static const char *TRUSTED = "0123456789abcdef0123456789abcdef01234567";
static const char *OTHER_COMMIT = "deadbeefdeadbeefdeadbeefdeadbeefdeadbeef";

static const char *fixture_dir(void) {
  const char *e = getenv("LVMPS_V111_FIXTURE_DIR");
  if (e && e[0]) return e;
#ifdef LVMPS_V111_FIXTURE_DIR
  return LVMPS_V111_FIXTURE_DIR;
#else
  return "/var/tmp/lv-mps-m0v/real/build/v111/tests/fixtures";
#endif
}

typedef struct {
  lv_arena *arena;
  lv_handle_table *handles;
  lv_cell_core *cells;
  lv_plugin_loader *loader;
  lv_fault_log *faults;
  lv_mechanism_table mech;
} boot_env;

static int env_up(boot_env *e) {
  memset(e, 0, sizeof(*e));
  lv_err err = lvmps_arena_create(g_store, sizeof(g_store), &e->arena);
  if (err != LV_OK) return 0;
  lv_handle_config hc;
  memset(&hc, 0, sizeof(hc));
  hc.issuance_domain = 91; hc.boot_generation = lvmps_boot_generation();
  hc.pool_epoch = 5; hc.capacity = 64;
  if (lvmps_handle_table_create(e->arena, &hc, &e->handles) != LV_OK) return 0;
  lv_cell_core_config cc;
  memset(&cc, 0, sizeof(cc));
  cc.arena = e->arena; cc.realm = 101; cc.max_cells = 32;
  if (lvmps_cell_core_create(&cc, &e->cells) != LV_OK) return 0;
  lv_fault_log_config fc = {32u, 0u};
  if (lvmps_fault_log_create(e->arena, &fc, &e->faults) != LV_OK) return 0;
  e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
  e->mech.struct_size = (uint32_t)sizeof(e->mech);
  e->mech.capability_mask = 0;
  lv_plugin_loader_config lc;
  memset(&lc, 0, sizeof(lc));
  lc.arena = e->arena; lc.cells = e->cells; lc.handles = e->handles;
  lc.faults = e->faults; lc.mechanisms = &e->mech; lc.issuance_domain = 91;
  lc.max_plugins = 32;
  if (lvmps_plugin_loader_create(&lc, &e->loader) != LV_OK) return 0;
  return 1;
}

static int boot_new(boot_env *e, lv_boot **b) {
  *b = NULL;
  lv_boot_config cfg;
  memset(&cfg, 0, sizeof(cfg));
  cfg.arena = e->arena; cfg.cells = e->cells; cfg.handles = e->handles;
  cfg.loader = e->loader; cfg.faults = e->faults; cfg.mechanisms = &e->mech;
  cfg.trusted_commit = TRUSTED; cfg.issuance_domain = 91; cfg.flags = 0;
  return lvmps_boot_create(&cfg, b) == LV_OK && *b != NULL;
}

static int stage_is(lv_boot *b, lv_boot_stage want) {
  lv_boot_attempt a;
  memset(&a, 0, sizeof(a));
  return lvmps_boot_status(b, &a) == LV_OK && a.stage == want;
}

static void image_dev(lv_program_image *im, const lv_artifact *arts, uint32_t n,
                      const char *commit, uint32_t flags, const char *sigref) {
  memset(im, 0, sizeof(*im));
  im->repo = "lv-mps";
  im->commit = commit ? commit : TRUSTED;
  im->image_format = LVMPS_IMAGE_FORMAT_VERSION;
  im->abi_major = LVMPS_ABI_MAJOR; im->abi_minor = 0; im->abi_patch = 0;
  im->codec_version = LVMPS_CODEC_VERSION;
  im->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
  im->artifacts = arts; im->artifact_count = n;
  im->manifest_root = "manifests"; im->compat_manifest = "compat";
  im->signature_ref = sigref;
  im->flags = flags;
}

static void digest_init(lv_digest *d, uint8_t seed) {
  memset(d, 0, sizeof(*d));
  d->algorithm = LVMPS_DIGEST_SHA256; d->reserved = 0;
  for (uint32_t i = 0; i < LVMPS_DIGEST_BYTES; ++i) d->bytes[i] = (uint8_t)(seed + i);
}

static void spec_kernel(lv_plugin_load_spec *s) {
  memset(s, 0, sizeof(*s));
  s->role = LV_PLUGIN_ROLE_KERNEL;
  s->cell_max_inflight = 2; s->cell_quota_units = 100; s->flags = 0;
}

static int trace_count(const char *path, const char *needle) {
  FILE *f = fopen(path, "r");
  if (!f) return 0;
  char line[256];
  int c = 0;
  while (fgets(line, sizeof(line), f)) if (strstr(line, needle)) c++;
  fclose(f);
  return c;
}

static int plugin_active(boot_env *e, uint64_t load_id) {
  lv_plugin_load_record r;
  memset(&r, 0, sizeof(r));
  return lvmps_plugin_loader_get(e->loader, load_id, &r) == LV_OK &&
         r.state == LV_PLUGIN_ACTIVE;
}
static int plugin_not_active(boot_env *e, uint64_t load_id) {
  lv_plugin_load_record r;
  memset(&r, 0, sizeof(r));
  lv_err err = lvmps_plugin_loader_get(e->loader, load_id, &r);
  return err == LV_E_STALE_HANDLE || (err == LV_OK && r.state != LV_PLUGIN_ACTIVE);
}
static int cell_gone(boot_env *e, lv_cell_id id) {
  lv_cell_info ci;
  memset(&ci, 0, sizeof(ci));
  lv_err err = lvmps_cell_core_get(e->cells, &id, &ci);
  return err == LV_E_STALE_HANDLE || (err == LV_OK && ci.state == LV_CELL_DESTROYED);
}

int main(int argc, char **argv) {
  probe_run r;
  probe_run_init(&r, "M0-P16", argc, argv);
  char trace[128];
  snprintf(trace, sizeof(trace), "/tmp/lvmps-m0v-boot-trace-%ld", (long)getpid());
  unlink(trace);
  (void)setenv("LVMPS_TEST_TRACE", trace, 1);
  (void)setenv("LVMPS_V111_FIXTURE_DIR", fixture_dir(), 1);

  boot_env e;
  int env_ok = env_up(&e);
  lv_artifact arts[1];
  memset(arts, 0, sizeof(arts));
  arts[0].name = "plugins/loader_ok.so";
  digest_init(&arts[0].digest, 0x11);
  char p_ok[512], p_alt[512], p_fail[512];
  snprintf(p_ok, sizeof(p_ok), "%s/loader_ok.so", fixture_dir());
  snprintf(p_alt, sizeof(p_alt), "%s/loader_ok_alt.so", fixture_dir());
  snprintf(p_fail, sizeof(p_fail), "%s/loader_init_fail.so", fixture_dir());
  lv_plugin_load_spec spec;
  spec_kernel(&spec);
  lv_diag diag;
  lv_boot_attempt att;
  lv_program_image im;
  lv_boot *b = NULL;

  /* B0: create / SELECTED / invalid create config */
  {
    int made = env_ok && boot_new(&e, &b);
    memset(&att, 0, sizeof(att));
    lv_err sr = made ? lvmps_boot_status(b, &att) : LV_E_INTERNAL;
    lv_boot *bad = NULL;
    lv_boot_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.arena = e.arena; cfg.cells = e.cells; cfg.handles = e.handles;
    cfg.loader = e.loader; cfg.faults = e.faults; cfg.mechanisms = &e.mech;
    cfg.trusted_commit = TRUSTED; cfg.issuance_domain = 91; cfg.flags = 0;
    lv_boot_config c2 = cfg; c2.trusted_commit = "";
    lv_err e_empty = lvmps_boot_create(&c2, &bad);
    c2 = cfg; c2.flags = 1u;
    lv_err e_flags = lvmps_boot_create(&c2, &bad);
    c2 = cfg; c2.issuance_domain = 0;
    lv_err e_dom = lvmps_boot_create(&c2, &bad);
    lv_err e_null = lvmps_boot_create(NULL, &bad);
    int ok = made && sr == LV_OK && att.stage == LV_BOOT_SELECTED &&
             att.last_error == LV_OK && att.checks_passed == 0 && bad == NULL &&
             e_empty == LV_E_INTERNAL && e_flags == LV_E_INTERNAL &&
             e_dom == LV_E_INTERNAL && e_null == LV_E_INTERNAL;
    probe_check(&r, "B0_create_selected_and_invalid_config", ok,
                "made=%d stage=%u err=%s checks=0x%x invalid=%s/%s/%s/%s",
                made, att.stage, lvmps_err_name(att.last_error), att.checks_passed,
                lvmps_err_name(e_empty), lvmps_err_name(e_flags), lvmps_err_name(e_dom),
                lvmps_err_name(e_null));
  }

  /* B1: dev image select+verify: A0 only, A1-A3 never set */
  {
    int made = boot_new(&e, &b);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(b, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(b, &diag) : sel;
    memset(&att, 0, sizeof(att));
    lv_err sr = made ? lvmps_boot_status(b, &att) : LV_E_INTERNAL;
    int ok = made && sel == LV_OK && vfy == LV_OK && sr == LV_OK &&
             att.stage == LV_BOOT_STAGING &&
             att.checks_passed == LV_BOOT_CHECK_A0 &&
             (att.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0 &&
             att.checks_failed == 0 && att.image_commit == im.commit;
    probe_check(&r, "B1_dev_select_verify_A0_only", ok,
                "select=%s verify=%s stage=%u checks_passed=0x%x checks_failed=0x%x A1A3_clear=%d",
                lvmps_err_name(sel), lvmps_err_name(vfy), att.stage, att.checks_passed,
                att.checks_failed,
                (att.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0);
  }

  /* B2: verify on unselected boot and commit with no initial plugin fail closed */
  {
    lv_boot *nb = NULL;
    int made = boot_new(&e, &nb);
    lv_err early = made ? lvmps_boot_verify_image(nb, &diag) : LV_E_INTERNAL;
    int early_stage_ok = made && stage_is(nb, LV_BOOT_SELECTED);
    lv_boot *cb = NULL;
    int made2 = boot_new(&e, &cb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made2 ? lvmps_boot_select(cb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(cb, &diag) : sel;
    lv_err cm = vfy == LV_OK ? lvmps_boot_commit(cb, &diag) : vfy;
    memset(&att, 0, sizeof(att));
    lv_err sr = made2 ? lvmps_boot_status(cb, &att) : LV_E_INTERNAL;
    int ok = made && early == LV_E_NOT_READY && early_stage_ok &&
             made2 && sel == LV_OK && vfy == LV_OK && cm == LV_E_NOT_READY &&
             sr == LV_OK && att.stage == LV_BOOT_FAILED &&
             att.last_error == LV_E_NOT_READY && att.checks_passed == LV_BOOT_CHECK_A0;
    probe_check(&r, "B2_stage_guards_and_commit_requires_initial", ok,
                "early_verify=%s stage_still_selected=%d commit_no_initial=%s stage=%u checks=0x%x",
                lvmps_err_name(early), early_stage_ok, lvmps_err_name(cm), att.stage,
                att.checks_passed);
  }

  /* B3: full dev flow: select->verify->load initial->commit ACTIVE; post-commit
   * abort rejected; committed plugin stays ACTIVE; A0 only. */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(fb, &diag) : sel;
    lv_plugin_load_record rec;
    memset(&rec, 0, sizeof(rec));
    lv_err ld = vfy == LV_OK ? lvmps_boot_load_initial(fb, p_ok, &spec, &rec, &diag) : vfy;
    lv_boot_attempt mid;
    memset(&mid, 0, sizeof(mid));
    if (made) lvmps_boot_status(fb, &mid);
    lv_err cm = ld == LV_OK ? lvmps_boot_commit(fb, &diag) : ld;
    memset(&att, 0, sizeof(att));
    if (made) lvmps_boot_status(fb, &att);
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    lv_boot_attempt after;
    memset(&after, 0, sizeof(after));
    if (made) lvmps_boot_status(fb, &after);
    int ok = made && sel == LV_OK && vfy == LV_OK && ld == LV_OK && mid.stage == LV_BOOT_STAGING &&
             rec.load_id != 0 && rec.state == LV_PLUGIN_ACTIVE &&
             cm == LV_OK && att.stage == LV_BOOT_ACTIVE &&
             att.checks_passed == LV_BOOT_CHECK_A0 && att.checks_failed == 0 &&
             ab == LV_E_NOT_READY && after.stage == LV_BOOT_ACTIVE &&
             plugin_active(&e, rec.load_id);
    probe_check(&r, "B3_dev_full_flow_commit_active_post_abort_rejected", ok,
                "select=%s verify=%s load=%s commit=%s stage=%u checks=0x%x post_abort=%s stage_after=%u plugin_active=%d",
                lvmps_err_name(sel), lvmps_err_name(vfy), lvmps_err_name(ld),
                lvmps_err_name(cm), att.stage, att.checks_passed, lvmps_err_name(ab),
                after.stage, plugin_active(&e, rec.load_id));
  }

  /* B4: trusted commit mismatch rejected before staging; subsequent verify fails */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, OTHER_COMMIT, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_reason sreason = diag.reason;
    memset(&att, 0, sizeof(att));
    if (made) lvmps_boot_status(fb, &att);
    lv_err vfy = made ? lvmps_boot_verify_image(fb, &diag) : LV_E_INTERNAL;
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    int ok = made && sel == LV_E_OUT_OF_SCOPE && sreason == LV_REASON_OUT_OF_SCOPE &&
             att.stage == LV_BOOT_REJECTED && att.last_error == LV_E_OUT_OF_SCOPE &&
             att.checks_passed == 0 && vfy == LV_E_NOT_READY && ab == LV_OK &&
             stage_is(fb, LV_BOOT_ABORTED);
    probe_check(&r, "B4_untrusted_commit_rejected", ok,
                "select=%s reason=%s stage=%u verify_after=%s abort=%s",
                lvmps_err_name(sel), lvmps_reason_name(sreason), att.stage,
                lvmps_err_name(vfy), lvmps_err_name(ab));
  }

  /* B5: dev/release flag-signature rules: exactly one profile; dev has no
   * signature_ref; release needs non-empty signature_ref; neither verified. */
  {
    struct { const char *name; uint32_t flags; const char *sig; int accept; } cs[] = {
      {"dev_with_sig", LV_IMAGE_FLAG_DEV_UNSIGNED, "sig:ref", 0},
      {"release_without_sig", LV_IMAGE_FLAG_RELEASE_SIGNED, NULL, 0},
      {"release_empty_sig", LV_IMAGE_FLAG_RELEASE_SIGNED, "", 0},
      {"both_flags", LV_IMAGE_FLAG_DEV_UNSIGNED | LV_IMAGE_FLAG_RELEASE_SIGNED, NULL, 0},
      {"no_flag", LV_IMAGE_FLAG_NONE, NULL, 0},
      {"reserved_bit", LV_IMAGE_FLAG_DEV_UNSIGNED | 0x10u, NULL, 0},
      {"dev_ok", LV_IMAGE_FLAG_DEV_UNSIGNED, NULL, 1},
      {"release_ok", LV_IMAGE_FLAG_RELEASE_SIGNED, "sig:release:ref", 1},
    };
    int all_ok = 1;
    char detail[512] = "all profile rules ok";
    for (size_t i = 0; i < sizeof(cs) / sizeof(cs[0]); ++i) {
      lv_boot *fb = NULL;
      int made = boot_new(&e, &fb);
      image_dev(&im, arts, 1, TRUSTED, cs[i].flags, cs[i].sig);
      lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
      int pass = cs[i].accept ? (sel == LV_OK) : (sel == LV_E_OUT_OF_SCOPE);
      if (!pass || !made) {
        all_ok = 0;
        snprintf(detail, sizeof(detail), "case=%s sel=%s expected=%s", cs[i].name,
                 lvmps_err_name(sel), cs[i].accept ? "OK" : "E_OUT_OF_SCOPE");
        break;
      }
    }
    probe_check(&r, "B5_dev_release_signature_profile_rules", all_ok, "%s", detail);
  }

  /* B6: A0 loadable checks at select vs verify: base fields at select,
   * artifact list/name/digest at verify; A0 not claimed on failure. */
  {
    int all_ok = 1;
    char detail[512] = "all A0/base checks ok";
    struct a0case {
      const char *name; int stage; /* 0 select, 1 verify */
      lv_err expect; lv_reason reason;
    };
    struct a0case cases[8];
    int nc = 0;
    /* select-stage base checks */
    cases[nc++] = (struct a0case){"bad_format", 0, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH};
    cases[nc++] = (struct a0case){"bad_abi_major", 0, LV_E_TYPE_MISMATCH, LV_REASON_ABI_INCOMPATIBLE};
    cases[nc++] = (struct a0case){"bad_codec", 0, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH};
    cases[nc++] = (struct a0case){"bad_schema", 0, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH};
    /* verify-stage artifact checks */
    cases[nc++] = (struct a0case){"empty_artifacts", 1, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE};
    cases[nc++] = (struct a0case){"zero_digest", 1, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE};
    cases[nc++] = (struct a0case){"bad_digest_alg", 1, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH};
    cases[nc++] = (struct a0case){"escape_artifact_name", 1, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE};

    for (int i = 0; i < nc && all_ok; ++i) {
      lv_boot *fb = NULL;
      int made = boot_new(&e, &fb);
      lv_artifact a[1];
      memset(a, 0, sizeof(a));
      a[0].name = "plugins/loader_ok.so";
      digest_init(&a[0].digest, 0x22);
      lv_program_image img;
      image_dev(&img, a, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
      const char *nm = cases[i].name;
      if (strcmp(nm, "bad_format") == 0) img.image_format = 99;
      else if (strcmp(nm, "bad_abi_major") == 0) img.abi_major = 2;
      else if (strcmp(nm, "bad_codec") == 0) img.codec_version = 99;
      else if (strcmp(nm, "bad_schema") == 0) img.type_schema_version = 99;
      else if (strcmp(nm, "empty_artifacts") == 0) { img.artifacts = NULL; img.artifact_count = 0; }
      else if (strcmp(nm, "zero_digest") == 0) { memset(a[0].digest.bytes, 0, LVMPS_DIGEST_BYTES); a[0].digest.algorithm = LVMPS_DIGEST_SHA256; a[0].digest.reserved = 0; }
      else if (strcmp(nm, "bad_digest_alg") == 0) a[0].digest.algorithm = 7;
      else if (strcmp(nm, "escape_artifact_name") == 0) a[0].name = "../evil.so";
      lv_diag d;
      lvmps_diag_clear(&d);
      lv_err err;
      if (cases[i].stage == 0) {
        err = made ? lvmps_boot_select(fb, &img, &d) : LV_E_INTERNAL;
      } else {
        lv_err sel = made ? lvmps_boot_select(fb, &img, &d) : LV_E_INTERNAL;
        err = sel == LV_OK ? lvmps_boot_verify_image(fb, &d) : sel;
      }
      memset(&att, 0, sizeof(att));
      if (made) lvmps_boot_status(fb, &att);
      int pass = made && err == cases[i].expect && d.reason == cases[i].reason &&
                 att.stage == LV_BOOT_REJECTED && att.last_error == cases[i].expect &&
                 (att.checks_passed & LV_BOOT_CHECK_A0) == 0;
      if (!pass) {
        all_ok = 0;
        snprintf(detail, sizeof(detail), "case=%s err=%s reason=%s stage=%u last_err=%s checks=0x%x",
                 nm, lvmps_err_name(err), lvmps_reason_name(d.reason), att.stage,
                 lvmps_err_name(att.last_error), att.checks_passed);
      }
    }
    probe_check(&r, "B6_A0_select_verify_rejections", all_ok, "%s", detail);
  }

  /* B7: initial load failure cleans previously loaded initial plugin, marks
   * FAILED, calls fini, leaves no ACTIVE; abort retry -> ABORTED. */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(fb, &diag) : sel;
    lv_plugin_load_record r1, r2;
    memset(&r1, 0, sizeof(r1)); memset(&r2, 0, sizeof(r2));
    lv_err l1 = vfy == LV_OK ? lvmps_boot_load_initial(fb, p_alt, &spec, &r1, &diag) : vfy;
    int active1 = l1 == LV_OK && plugin_active(&e, r1.load_id);
    lv_err l2 = l1 == LV_OK ? lvmps_boot_load_initial(fb, p_fail, &spec, &r2, &diag) : l1;
    memset(&att, 0, sizeof(att));
    if (made) lvmps_boot_status(fb, &att);
    int cleaned = l1 == LV_OK && plugin_not_active(&e, r1.load_id) && cell_gone(&e, r1.cell);
    int fini_ok = trace_count(trace, "fini:alt:magic") >= 1;
    int initfail_fini = trace_count(trace, "fini:after-init-fail") >= 1;
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    int ok = made && sel == LV_OK && vfy == LV_OK && l1 == LV_OK && active1 &&
             l2 == LV_E_NOT_READY && r2.state == LV_PLUGIN_FAILED &&
             att.stage == LV_BOOT_FAILED && att.last_error == LV_E_NOT_READY &&
             cleaned && fini_ok && initfail_fini && ab == LV_OK &&
             stage_is(fb, LV_BOOT_ABORTED);
    probe_check(&r, "B7_initial_failure_cleans_previous_failed", ok,
                "load1=%s active1=%d load2=%s r2_state=%u stage=%u cleaned=%d fini_ok=%d initfail_fini=%d abort=%s",
                lvmps_err_name(l1), active1, lvmps_err_name(l2), r2.state, att.stage,
                cleaned, fini_ok, initfail_fini, lvmps_err_name(ab));
  }

  /* B8: non-kernel role initial material rejected, attempt FAILED, abort ok */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(fb, &diag) : sel;
    lv_plugin_load_spec us = spec;
    us.role = LV_PLUGIN_ROLE_USER;
    lv_plugin_load_record rr;
    memset(&rr, 0, sizeof(rr));
    lv_err lr = vfy == LV_OK ? lvmps_boot_load_initial(fb, p_ok, &us, &rr, &diag) : vfy;
    memset(&att, 0, sizeof(att));
    if (made) lvmps_boot_status(fb, &att);
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    int ok = made && sel == LV_OK && vfy == LV_OK && lr == LV_E_OUT_OF_SCOPE &&
             rr.load_id == 0 && att.stage == LV_BOOT_FAILED &&
             att.last_error == LV_E_OUT_OF_SCOPE && ab == LV_OK &&
             stage_is(fb, LV_BOOT_ABORTED);
    probe_check(&r, "B8_user_role_initial_rejected", ok,
                "load=%s stage=%u abort=%s stage_after=%u", lvmps_err_name(lr),
                att.stage, lvmps_err_name(ab),
                (lvmps_boot_status(fb, &att) == LV_OK) ? att.stage : 999u);
  }

  /* B9: abort before commit unloads initial material; commit after abort
   * rejected; repeated abort on ABORTED is safe. */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_DEV_UNSIGNED, NULL);
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(fb, &diag) : sel;
    lv_plugin_load_record r1;
    memset(&r1, 0, sizeof(r1));
    lv_err l1 = vfy == LV_OK ? lvmps_boot_load_initial(fb, p_alt, &spec, &r1, &diag) : vfy;
    int active1 = l1 == LV_OK && plugin_active(&e, r1.load_id);
    lv_err ab1 = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    lv_err ab2 = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    lv_err cm = made ? lvmps_boot_commit(fb, &diag) : LV_E_INTERNAL;
    int ok = made && sel == LV_OK && vfy == LV_OK && l1 == LV_OK && active1 &&
             ab1 == LV_OK && ab2 == LV_OK && cm == LV_E_NOT_READY &&
             plugin_not_active(&e, r1.load_id) && cell_gone(&e, r1.cell) &&
             stage_is(fb, LV_BOOT_ABORTED);
    probe_check(&r, "B9_abort_unloads_initial_commit_after_abort_rejected", ok,
                "load=%s active=%d abort1=%s abort2=%s commit_after=%s plugin_active=%d",
                lvmps_err_name(l1), active1, lvmps_err_name(ab1), lvmps_err_name(ab2),
                lvmps_err_name(cm), plugin_active(&e, r1.load_id));
  }

  /* B10: release-signed image full flow accepted (reference consistency only;
   * signature is not verified by the mechanism); A0 only; post-commit abort rejected. */
  {
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    image_dev(&im, arts, 1, TRUSTED, LV_IMAGE_FLAG_RELEASE_SIGNED, "sig:release:ref");
    lv_err sel = made ? lvmps_boot_select(fb, &im, &diag) : LV_E_INTERNAL;
    lv_err vfy = sel == LV_OK ? lvmps_boot_verify_image(fb, &diag) : sel;
    lv_plugin_load_record r1;
    memset(&r1, 0, sizeof(r1));
    lv_err l1 = vfy == LV_OK ? lvmps_boot_load_initial(fb, p_alt, &spec, &r1, &diag) : vfy;
    lv_err cm = l1 == LV_OK ? lvmps_boot_commit(fb, &diag) : l1;
    memset(&att, 0, sizeof(att));
    if (made) lvmps_boot_status(fb, &att);
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    int ok = made && sel == LV_OK && vfy == LV_OK && l1 == LV_OK && cm == LV_OK &&
             att.stage == LV_BOOT_ACTIVE && att.checks_passed == LV_BOOT_CHECK_A0 &&
             (att.checks_passed & (LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2 | LV_BOOT_CHECK_A3)) == 0 &&
             ab == LV_E_NOT_READY && plugin_active(&e, r1.load_id);
    probe_check(&r, "B10_release_signed_flow_A0_only", ok,
                "select=%s verify=%s load=%s commit=%s stage=%u checks=0x%x post_abort=%s plugin_active=%d",
                lvmps_err_name(sel), lvmps_err_name(vfy), lvmps_err_name(l1),
                lvmps_err_name(cm), att.stage, att.checks_passed, lvmps_err_name(ab),
                plugin_active(&e, r1.load_id));
  }

  /* B11: NULL/status argument errors and fresh abort => ABORTED */
  {
    lv_err s0 = lvmps_boot_status(NULL, &att);
    lv_boot *fb = NULL;
    int made = boot_new(&e, &fb);
    lv_err s2 = made ? lvmps_boot_status(fb, NULL) : LV_E_INTERNAL;
    lv_err selnull = made ? lvmps_boot_select(fb, NULL, &diag) : LV_E_INTERNAL;
    lv_err ab = made ? lvmps_boot_abort(fb, &diag) : LV_E_INTERNAL;
    int ok = s0 == LV_E_INTERNAL && s2 == LV_E_INTERNAL && selnull == LV_E_INTERNAL &&
             ab == LV_OK && made && stage_is(fb, LV_BOOT_ABORTED);
    probe_check(&r, "B11_null_args_and_abort_selected", ok,
                "status_null_boot=%s status_null_out=%s select_null_image=%s abort=%s",
                lvmps_err_name(s0), lvmps_err_name(s2), lvmps_err_name(selnull),
                lvmps_err_name(ab));
  }

  unlink(trace);
  return probe_run_finish(&r);
}
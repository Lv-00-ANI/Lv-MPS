/* Real-ABI M1 initial material group integration tests.
 *
 * Happy path: loads the seven real $(BUILD)/v111/kplug/kplug_*.so materials in
 * plan order through the real Stage-0 boot + kernel loader, resolves their
 * service ops symbols, installs base checkers/base types, seals the type
 * system, opens lv_initial_services and commits to ACTIVE.
 *
 * Failure injection (each in a private /var/tmp copy of the kplug directory,
 * never mutating the build products):
 *   - corrupt kplug_base_checkers.so        (load failure after 4 loaded)
 *   - missing kplug_base_types.so           (load failure after 5 loaded)
 *   - corrupt kplug_decider_cic.so          (load failure after 3 loaded)
 *   - fake base_types plugin without ops    (symbol resolution failure)
 *   - fake base_types plugin with API 99    (ops version mismatch)
 *   - fake base_types install returning err (install failure)
 *   - fake base_types install no-op         (type-system seal failure)
 * Every failure must leave the boot attempt FAILED, unload already-loaded
 * materials in reverse order (fini + Cell destroyed + record UNLOADED), return
 * zeroed services, report loaded-before-failure count and refuse commit.
 *
 * The fake base_types plugins are test-only failure-injection doubles compiled
 * at test runtime from ASCII C source with the system C compiler; they are
 * never part of the library and never used as happy-path evidence.
 */
#include "boot_env_util.h"
#include "m1_initial_test_util.h"

#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

typedef struct real_env {
    void *mem;
    size_t mem_size;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_boot *boot;
    m1i_fixture fx;
} real_env;

static const char *kplug_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
#ifdef LVMPS_V111_KPLUG_DIR
    return LVMPS_V111_KPLUG_DIR;
#else
    return "build/linux/v111/kplug";
#endif
}

static bool services_zeroed(const lv_initial_services *svc)
{
    return svc->api_version == 0u && svc->struct_size == 0u &&
           svc->meta_loader == NULL && svc->kernel_auth == NULL &&
           svc->type_system == NULL && svc->constraint == NULL &&
           svc->type_decider == NULL && svc->loaded_count == 0u &&
           svc->reserved == 0u;
}

static int real_env_start(real_env *e, const char *plugin_dir)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_boot_config bcfg;
    lv_diag diag;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->mem_size = 32u * 1024u * 1024u;
    if (posix_memalign(&e->mem, 64u, e->mem_size) != 0) {
        return -1;
    }
    if (lvmps_arena_create(e->mem, e->mem_size, &e->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 1u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 1u;
    ccfg.max_cells = 64u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
    fcfg.reserved = 16u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return -1;
    }
    if (lvmps_judge_create(e->arena, &e->judge) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = 1u;
    gcfg.max_hooks = 16u;
    gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) {
        return -1;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    e->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
                              LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH |
                              LV_MECH_FAULT_EMIT | LV_MECH_CLOCK_MONO |
                              LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    e->mech.arena_alloc = lvmps_arena_alloc;
    e->mech.handle_require = lvmps_handle_require;
    e->mech.gate_admit = lvmps_gate_admit;
    e->mech.gate_finish = lvmps_gate_finish;
    e->mech.fault_emit = lvmps_fault_emit;
    e->mech.clock_mono = lvmps_clock_mono;
    e->mech.clock_wall = lvmps_clock_wall;
    e->mech.judge_decide = lvmps_judge_decide;

    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.judge = e->judge;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = 1u;
    lcfg.max_plugins = 64u;
    lcfg.flags = 0u;
    if (lvmps_plugin_loader_create(&lcfg, &e->loader) != LV_OK) {
        return -1;
    }

    m1i_fixture_init(&e->fx, plugin_dir);
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = e->arena;
    bcfg.cells = e->cells;
    bcfg.handles = e->handles;
    bcfg.loader = e->loader;
    bcfg.faults = e->faults;
    bcfg.mechanisms = &e->mech;
    bcfg.trusted_commit = M1I_COMMIT;
    bcfg.issuance_domain = 1u;
    bcfg.flags = 0u;
    err = lvmps_boot_create(&bcfg, &e->boot);
    if (err != LV_OK) {
        return -1;
    }
    lvmps_diag_clear(&diag);
    err = lvmps_boot_select(e->boot, &e->fx.image, &diag);
    if (err != LV_OK) {
        return -1;
    }
    err = lvmps_boot_verify_image(e->boot, &diag);
    if (err != LV_OK) {
        return -1;
    }
    return 0;
}

static void real_env_fini(real_env *e)
{
    if (e->mem != NULL) {
        free(e->mem);
        e->mem = NULL;
    }
}

static uint32_t loader_count(real_env *e)
{
    uint32_t count = 0u;
    (void)lvmps_plugin_loader_count(e->loader, &count);
    return count;
}

static int stage_of(real_env *e)
{
    lv_boot_attempt st;
    memset(&st, 0, sizeof(st));
    if (lvmps_boot_status(e->boot, &st) != LV_OK) {
        return -1;
    }
    return (int)st.stage;
}

static lv_err run_group(real_env *e, lv_initial_services *svc,
                        lv_plugin_load_record *recs, uint32_t *cnt,
                        lv_diag *diag)
{
    memset(svc, 0xAA, sizeof(*svc));
    memset(recs, 0x5A, sizeof(*recs) * 8u);
    *cnt = 99u;
    lvmps_diag_clear(diag);
    return lvmps_boot_load_initial_group(e->boot, &e->fx.plan, svc, recs, 8u,
                                         cnt, diag);
}

/* After a failed group load: the first 'count' materials loaded and were
 * cleaned up in reverse order by the boot transaction. Check their final
 * records (UNLOADED, no fini failure) and destroyed Cells. */
static void check_cleaned(real_env *e, const lv_plugin_load_record *recs,
                          uint32_t count)
{
    uint32_t i;

    for (i = 0u; i < count; ++i) {
        lv_plugin_load_record got;
        lv_cell_info info;

        T_CHECK(recs[i].plugin_id != NULL &&
                strcmp(recs[i].plugin_id, k_m1i_plugin_ids[i]) == 0);
        T_CHECK_EQ_INT(recs[i].plugin_version, 1u);
        T_CHECK_EQ_INT(recs[i].state, LV_PLUGIN_UNLOADED);
        T_CHECK_EQ_INT(recs[i].flags, LV_PLUGIN_RECORD_NONE);
        T_CHECK_EQ_INT(recs[i].last_error, LV_OK);
        T_CHECK(recs[i].load_id != 0u);
        memset(&got, 0, sizeof(got));
        T_CHECK_EQ_INT(lvmps_plugin_loader_get(e->loader, recs[i].load_id,
                                                &got),
                       LV_OK);
        T_CHECK_EQ_INT(got.state, LV_PLUGIN_UNLOADED);
        memset(&info, 0, sizeof(info));
        T_CHECK_EQ_INT(lvmps_cell_core_get(e->cells, &recs[i].cell, &info),
                       LV_OK);
        T_CHECK_EQ_INT(info.state, LV_CELL_DESTROYED);
    }
}

/* ------------------------------------------------------------------ files */

static int copy_file(const char *src, const char *dst)
{
    int in = open(src, O_RDONLY);
    int out;
    uint8_t buf[8192];

    if (in < 0) {
        return -1;
    }
    out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) {
        close(in);
        return -1;
    }
    for (;;) {
        ssize_t n = read(in, buf, sizeof(buf));
        ssize_t off = 0;
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(in);
            close(out);
            return -1;
        }
        if (n == 0) {
            break;
        }
        while (off < n) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w <= 0) {
                if (w < 0 && errno == EINTR) {
                    continue;
                }
                close(in);
                close(out);
                return -1;
            }
            off += w;
        }
    }
    close(in);
    close(out);
    return 0;
}

/* Copy every *.so from the real kplug directory into a fresh private
 * /var/tmp directory; returns 0 on success. */
static int copy_kplug_dir(const char *src, char *dst, size_t dst_cap)
{
    char tmpl[] = "/var/tmp/m1init-kplug-XXXXXX";
    char *made = mkdtemp(tmpl);
    DIR *dir;
    struct dirent *ent;

    if (made == NULL) {
        return -1;
    }
    if (snprintf(dst, dst_cap, "%s", made) >= (int)dst_cap) {
        return -1;
    }
    dir = opendir(src);
    if (dir == NULL) {
        return -1;
    }
    while ((ent = readdir(dir)) != NULL) {
        char sp[1200];
        char dp[1200];
        size_t len = strlen(ent->d_name);
        if (len < 4u || strcmp(ent->d_name + len - 3u, ".so") != 0) {
            continue;
        }
        if (snprintf(sp, sizeof(sp), "%s/%s", src, ent->d_name) >=
                (int)sizeof(sp) ||
            snprintf(dp, sizeof(dp), "%s/%s", dst, ent->d_name) >=
                (int)sizeof(dp)) {
            closedir(dir);
            return -1;
        }
        if (copy_file(sp, dp) != 0) {
            closedir(dir);
            return -1;
        }
    }
    closedir(dir);
    return 0;
}

static int corrupt_file(const char *path)
{
    static const char junk[] = "this is not an ELF shared object";
    return t_write_file(path, junk, sizeof(junk) - 1u);
}

/* -------------------------------------------------------- fake base_types */

static void append_str(char *buf, size_t cap, const char *s)
{
    size_t used = strlen(buf);
    size_t add = strlen(s);

    if (used + 1u >= cap) {
        return;
    }
    if (add > cap - used - 1u) {
        add = cap - used - 1u;
    }
    memcpy(buf + used, s, add);
    buf[used + add] = '\0';
}

static const char k_fake_prefix[] =
    "#include <lvmps/common.h>\n"
    "#include <lvmps/kernel/initial.h>\n"
    "#include <lvmps/kernel/plugin.h>\n"
    "#include <lvmps/kernel/type.h>\n"
    "#include <stddef.h>\n"
    "#include <stdint.h>\n"
    "#include <string.h>\n";

static const char k_fake_suffix[] =
    "static lv_err fake_init(const lv_kernel_plugin_env *env, void **state)\n"
    "{\n"
    "    (void)env;\n"
    "    if (state == NULL) { return LV_E_INTERNAL; }\n"
    "    *state = (void *)0x1;\n"
    "    return LV_OK;\n"
    "}\n"
    "static lv_err fake_fini(void *state) { (void)state; return LV_OK; }\n"
    "static const char *const k_deps[] = {\"kplug.base_checkers\"};\n"
    "static const lv_kernel_plugin_desc k_desc = {\n"
    "    .api_version = LVMPS_KERNEL_PLUGIN_API_VERSION,\n"
    "    .kind = (uint32_t)LV_KPLUG_KIND_GENERIC,\n"
    "    .version = 1u,\n"
    "    .flags = 0u,\n"
    "    .plugin_id = \"kplug.base_types\",\n"
    "    .plugin_id_hash = UINT64_C(0xeb3024a1cfa0fb43),\n"
    "    .abi_major = LVMPS_ABI_MAJOR,\n"
    "    .abi_minor = LVMPS_ABI_MINOR,\n"
    "    .required_mechanisms = 0u,\n"
    "    .dependencies = k_deps,\n"
    "    .dependency_count = 1u,\n"
    "    .reserved = 0u,\n"
    "    .build_id = \"m1-init-fake-base-types\",\n"
    "    .init = fake_init,\n"
    "    .fini = fake_fini\n"
    "};\n"
    "const lv_kernel_plugin_desc *lvmps_kernel_plugin_v1(void)\n"
    "{\n"
    "    return &k_desc;\n"
    "}\n";

static const char k_fake_no_ops[] = "/* no ops symbol exported */\n";

static const char k_fake_install_ok[] =
    "static lv_err fake_install(void *ctx, const lv_type_system_ops *ts,\n"
    "                           lv_diag *diag)\n"
    "{\n"
    "    (void)ctx; (void)ts; (void)diag;\n"
    "    return LV_OK;\n"
    "}\n";

static const char k_fake_install_fail[] =
    "static lv_err fake_install(void *ctx, const lv_type_system_ops *ts,\n"
    "                           lv_diag *diag)\n"
    "{\n"
    "    (void)ctx; (void)ts;\n"
    "    if (diag != NULL) {\n"
    "        memset(diag, 0, sizeof(*diag));\n"
    "        diag->status = LV_E_TYPE_MISMATCH;\n"
    "        diag->reason = LV_REASON_TYPE_MISMATCH;\n"
    "        diag->component = \"fake.base_types\";\n"
    "        diag->component_version = 1u;\n"
    "    }\n"
    "    return LV_E_TYPE_MISMATCH;\n"
    "}\n";

static const char k_fake_export_bad_version[] =
    "static const lv_base_types_ops k_fake_ops = {\n"
    "    99u, (uint32_t)sizeof(lv_base_types_ops), NULL, fake_install\n"
    "};\n"
    "const lv_base_types_ops *lvmps_base_types_ops_v1(void)\n"
    "{\n"
    "    return &k_fake_ops;\n"
    "}\n";

static const char k_fake_export_v1[] =
    "static const lv_base_types_ops k_fake_ops = {\n"
    "    1u, (uint32_t)sizeof(lv_base_types_ops), NULL, fake_install\n"
    "};\n"
    "const lv_base_types_ops *lvmps_base_types_ops_v1(void)\n"
    "{\n"
    "    return &k_fake_ops;\n"
    "}\n";

/* Build the fake base_types plugin for a copied kplug directory.
 * behavior: "no_ops", "bad_version", "install_fail", "install_noop". */
static int build_fake_base_types(const char *dir, const char *behavior)
{
    char src_path[1200];
    char so_path[1200];
    char incdir[1200];
    char src[8192];
    const char *root = getenv("LVMPS_V111_ROOT");
    char *argv[16];
    int rc;

    if (root == NULL || root[0] == '\0') {
        root = ".";
    }
    if (snprintf(src_path, sizeof(src_path), "%s/fake_base_types.c", dir) >=
            (int)sizeof(src_path) ||
        snprintf(so_path, sizeof(so_path), "%s/kplug_base_types.so", dir) >=
            (int)sizeof(so_path) ||
        snprintf(incdir, sizeof(incdir), "%s/include", root) >=
            (int)sizeof(incdir)) {
        return -1;
    }
    src[0] = '\0';
    append_str(src, sizeof(src), k_fake_prefix);
    if (strcmp(behavior, "no_ops") == 0) {
        append_str(src, sizeof(src), k_fake_no_ops);
    } else if (strcmp(behavior, "bad_version") == 0) {
        append_str(src, sizeof(src), k_fake_install_ok);
        append_str(src, sizeof(src), k_fake_export_bad_version);
    } else if (strcmp(behavior, "install_fail") == 0) {
        append_str(src, sizeof(src), k_fake_install_fail);
        append_str(src, sizeof(src), k_fake_export_v1);
    } else if (strcmp(behavior, "install_noop") == 0) {
        append_str(src, sizeof(src), k_fake_install_ok);
        append_str(src, sizeof(src), k_fake_export_v1);
    } else {
        return -1;
    }
    append_str(src, sizeof(src), k_fake_suffix);
    if (t_write_file(src_path, src, strlen(src)) != 0) {
        return -1;
    }
    argv[0] = "cc";
    argv[1] = "-std=c17";
    argv[2] = "-O2";
    argv[3] = "-fPIC";
    argv[4] = "-shared";
    argv[5] = "-I";
    argv[6] = incdir;
    argv[7] = src_path;
    argv[8] = "-o";
    argv[9] = so_path;
    argv[10] = NULL;
    rc = t_run(argv);
    if (rc != 0) {
        return -1;
    }
    return access(so_path, R_OK) == 0 ? 0 : -1;
}

/* ------------------------------------------------------------ happy path */

static void test_happy_path(void)
{
    real_env e;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    lv_boot_attempt st;
    lv_type_system_stats ts;
    uint32_t cnt = 0u;
    uint32_t i;
    lv_err err;

    for (i = 0u; i < M1I_REQUIRED_COUNT; ++i) {
        char path[1200];
        if (snprintf(path, sizeof(path), "%s/%s", kplug_dir(),
                     k_m1i_artifact_names[i]) >= (int)sizeof(path) ||
            access(path, R_OK) != 0) {
            fprintf(stderr, "missing real kplug .so: %s\n", path);
            T_CHECK(0);
            return;
        }
    }
    T_CHECK_EQ_INT(real_env_start(&e, kplug_dir()), 0);

    err = run_group(&e, &svc, recs, &cnt, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(cnt, M1I_REQUIRED_COUNT);
    T_CHECK_EQ_INT(diag.status, LV_OK);
    T_CHECK_EQ_INT(diag.reason, LV_REASON_NONE);

    /* Load records in plan order, all ACTIVE with the frozen identities. */
    for (i = 0u; i < M1I_REQUIRED_COUNT && i < cnt; ++i) {
        lv_plugin_load_record got;
        lv_cell_info info;
        uint32_t want_kind = (i == 3u) ? (uint32_t)LV_KPLUG_KIND_DECIDER
                                       : (uint32_t)LV_KPLUG_KIND_GENERIC;

        T_CHECK(recs[i].plugin_id != NULL &&
                strcmp(recs[i].plugin_id, k_m1i_plugin_ids[i]) == 0);
        T_CHECK_EQ_INT(recs[i].plugin_id_hash,
                       lvmps_fnv1a64(k_m1i_plugin_ids[i],
                                     strlen(k_m1i_plugin_ids[i])));
        T_CHECK_EQ_INT(recs[i].plugin_version, 1u);
        T_CHECK_EQ_INT(recs[i].state, LV_PLUGIN_ACTIVE);
        T_CHECK_EQ_INT(recs[i].kind, want_kind);
        T_CHECK(recs[i].load_id != 0u);
        T_CHECK(lvmps_cell_id_valid(recs[i].cell));
        memset(&got, 0, sizeof(got));
        T_CHECK_EQ_INT(lvmps_plugin_loader_get(e.loader, recs[i].load_id,
                                                &got),
                       LV_OK);
        T_CHECK_EQ_INT(got.state, LV_PLUGIN_ACTIVE);
        T_CHECK_EQ_INT(got.plugin_id_hash, recs[i].plugin_id_hash);
        memset(&info, 0, sizeof(info));
        T_CHECK_EQ_INT(lvmps_cell_core_get(e.cells, &recs[i].cell, &info),
                       LV_OK);
        T_CHECK_EQ_INT(info.state, LV_CELL_READY);
    }

    /* Opened service bundle. */
    T_CHECK_EQ_INT(svc.api_version, LVMPS_INITIAL_API_VERSION);
    T_CHECK_EQ_INT(svc.struct_size, (uint32_t)sizeof(lv_initial_services));
    T_CHECK(svc.meta_loader != NULL);
    T_CHECK(svc.kernel_auth != NULL);
    T_CHECK(svc.type_system != NULL);
    T_CHECK(svc.constraint != NULL);
    T_CHECK(svc.type_decider != NULL);
    T_CHECK_EQ_INT(svc.loaded_count, M1I_REQUIRED_COUNT);
    T_CHECK_EQ_INT(svc.reserved, 0u);
    if (svc.type_decider != NULL) {
        T_CHECK_EQ_INT(svc.type_decider->api_version,
                       LVMPS_DECIDER_API_VERSION);
        T_CHECK_EQ_INT(svc.type_decider->judge_kind, LV_JUDGE_TYPE);
        T_CHECK(svc.type_decider->id != NULL &&
                svc.type_decider->id[0] != '\0');
        T_CHECK(svc.type_decider->id != NULL &&
                svc.type_decider->id_hash ==
                    lvmps_fnv1a64(svc.type_decider->id,
                                  strlen(svc.type_decider->id)));
        T_CHECK(svc.type_decider->decide != NULL);
    }

    /* Boot attempt stayed in STAGING (commit is a separate step) and only A0
     * is claimed. */
    memset(&st, 0, sizeof(st));
    T_CHECK_EQ_INT(lvmps_boot_status(e.boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_STAGING);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(st.checks_failed, 0u);
    T_CHECK_EQ_INT(st.last_error, LV_OK);
    T_CHECK_EQ_INT(st.reason, LV_REASON_NONE);
    T_CHECK_EQ_INT(loader_count(&e), M1I_REQUIRED_COUNT);

    /* Type system wired and sealed: base checkers + base types registered. */
    memset(&ts, 0, sizeof(ts));
    ts.struct_size = (uint32_t)sizeof(ts);
    err = svc.type_system->stats(svc.type_system->ctx, &ts, &diag);
    T_CHECK_EQ_INT(err, LV_OK);
    T_CHECK_EQ_INT(ts.sealed, 1u);
    T_CHECK(ts.base_checker_count >= 1u);
    T_CHECK(ts.base_type_count >= 4u);
    T_CHECK(ts.checker_count >= ts.base_checker_count);
    T_CHECK(ts.type_count >= ts.base_type_count);
    T_CHECK_EQ_INT(ts.rejected_checkers, 0u);
    T_CHECK_EQ_INT(ts.rejected_types, 0u);

    /* Commit -> ACTIVE; a second group load is refused without side effects. */
    lvmps_diag_clear(&diag);
    T_CHECK_EQ_INT(lvmps_boot_commit(e.boot, &diag), LV_OK);
    memset(&st, 0, sizeof(st));
    T_CHECK_EQ_INT(lvmps_boot_status(e.boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_ACTIVE);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    {
        lv_initial_services svc2;
        lv_plugin_load_record recs2[8];
        uint32_t cnt2 = 77u;
        memset(&svc2, 0xAA, sizeof(svc2));
        memset(recs2, 0x5A, sizeof(recs2));
        lvmps_diag_clear(&diag);
        err = lvmps_boot_load_initial_group(e.boot, &e.fx.plan, &svc2, recs2,
                                            8u, &cnt2, &diag);
        T_CHECK_EQ_INT(err, LV_E_NOT_READY);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
        T_CHECK(services_zeroed(&svc2));
        T_CHECK_EQ_INT(cnt2, 0u);
        T_CHECK_EQ_INT(loader_count(&e), M1I_REQUIRED_COUNT);
        T_CHECK_EQ_INT(stage_of(&e), LV_BOOT_ACTIVE);
        T_CHECK_EQ_INT(lvmps_boot_abort(e.boot, &diag), LV_E_NOT_READY);
        T_CHECK_EQ_INT(diag.reason, LV_REASON_NOT_READY);
        T_CHECK_EQ_INT(stage_of(&e), LV_BOOT_ACTIVE);
    }
    real_env_fini(&e);
}

/* --------------------------------------------- failure injection helpers */

static void common_failure_checks(real_env *e, lv_err err, lv_err want_err,
                                  lv_reason want_reason,
                                  lv_initial_services *svc,
                                  lv_plugin_load_record *recs, uint32_t cnt,
                                  uint32_t want_loaded, uint32_t want_loader,
                                  lv_diag *diag)
{
    lv_boot_attempt st;
    lv_diag cdiag;

    if (err != want_err || cnt != want_loaded ||
        loader_count(e) != want_loader) {
        fprintf(stderr,
                "case mismatch: err=%s reason=%s detail=%s count=%u loader=%u\n",
                lvmps_err_name(err), lvmps_reason_name(diag->reason),
                diag->detail != NULL ? diag->detail : "(null)", cnt,
                loader_count(e));
    }
    T_CHECK_EQ_INT(err, want_err);
    T_CHECK_EQ_INT(diag->status, want_err);
    T_CHECK_EQ_INT(diag->reason, want_reason);
    T_CHECK_EQ_INT(cnt, want_loaded);
    T_CHECK(services_zeroed(svc));
    T_CHECK_EQ_INT(stage_of(e), LV_BOOT_FAILED);
    memset(&st, 0, sizeof(st));
    T_CHECK_EQ_INT(lvmps_boot_status(e->boot, &st), LV_OK);
    T_CHECK_EQ_INT(st.stage, LV_BOOT_FAILED);
    T_CHECK_EQ_INT(st.last_error, want_err);
    T_CHECK_EQ_INT(st.reason, want_reason);
    T_CHECK_EQ_INT(st.checks_passed, LV_BOOT_CHECK_A0);
    T_CHECK_EQ_INT(loader_count(e), want_loader);
    check_cleaned(e, recs, want_loaded);
    /* A failed attempt can never be committed; abort retries/confirms the
     * (already complete) cleanup and moves to ABORTED. */
    lvmps_diag_clear(&cdiag);
    T_CHECK_EQ_INT(lvmps_boot_commit(e->boot, &cdiag), LV_E_NOT_READY);
    T_CHECK_EQ_INT(stage_of(e), LV_BOOT_FAILED);
    lvmps_diag_clear(&cdiag);
    T_CHECK_EQ_INT(lvmps_boot_abort(e->boot, &cdiag), LV_OK);
    T_CHECK_EQ_INT(stage_of(e), LV_BOOT_ABORTED);
}

static void run_failure_case(const char *behavior, lv_err want_err,
                             lv_reason want_reason, uint32_t want_loaded,
                             uint32_t want_loader)
{
    real_env e;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 0u;
    char tmp[1200];
    lv_err err;

    if (copy_kplug_dir(kplug_dir(), tmp, sizeof(tmp)) != 0) {
        T_CHECK(0);
        return;
    }
    if (behavior != NULL) {
        if (build_fake_base_types(tmp, behavior) != 0) {
            fprintf(stderr, "fake base_types build failed: %s\n", behavior);
            T_CHECK(0);
            (void)t_rm_rf(tmp);
            return;
        }
    }
    if (real_env_start(&e, tmp) != 0) {
        T_CHECK(0);
        (void)t_rm_rf(tmp);
        return;
    }
    err = run_group(&e, &svc, recs, &cnt, &diag);
    common_failure_checks(&e, err, want_err, want_reason, &svc, recs, cnt,
                          want_loaded, want_loader, &diag);
    real_env_fini(&e);
    (void)t_rm_rf(tmp);
}

static void test_corrupt_base_checkers(void)
{
    char tmp[1200];
    char target[1300];
    real_env e;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 0u;
    lv_err err;

    if (copy_kplug_dir(kplug_dir(), tmp, sizeof(tmp)) != 0 ||
        snprintf(target, sizeof(target), "%s/kplug_base_checkers.so", tmp) >=
            (int)sizeof(target) ||
        corrupt_file(target) != 0 ||
        real_env_start(&e, tmp) != 0) {
        T_CHECK(0);
        return;
    }
    err = run_group(&e, &svc, recs, &cnt, &diag);
    common_failure_checks(&e, err, LV_E_NOT_READY, LV_REASON_NOT_READY, &svc,
                          recs, cnt, 4u, 5u, &diag);
    real_env_fini(&e);
    (void)t_rm_rf(tmp);
}

static void test_corrupt_decider(void)
{
    char tmp[1200];
    char target[1300];
    real_env e;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 0u;
    lv_err err;

    if (copy_kplug_dir(kplug_dir(), tmp, sizeof(tmp)) != 0 ||
        snprintf(target, sizeof(target), "%s/kplug_decider_cic.so", tmp) >=
            (int)sizeof(target) ||
        corrupt_file(target) != 0 ||
        real_env_start(&e, tmp) != 0) {
        T_CHECK(0);
        return;
    }
    err = run_group(&e, &svc, recs, &cnt, &diag);
    common_failure_checks(&e, err, LV_E_NOT_READY, LV_REASON_NOT_READY, &svc,
                          recs, cnt, 3u, 4u, &diag);
    real_env_fini(&e);
    (void)t_rm_rf(tmp);
}

static void test_missing_base_types(void)
{
    char tmp[1200];
    char target[1300];
    real_env e;
    lv_diag diag;
    lv_initial_services svc;
    lv_plugin_load_record recs[8];
    uint32_t cnt = 0u;
    lv_err err;

    if (copy_kplug_dir(kplug_dir(), tmp, sizeof(tmp)) != 0 ||
        snprintf(target, sizeof(target), "%s/kplug_base_types.so", tmp) >=
            (int)sizeof(target) ||
        unlink(target) != 0 || real_env_start(&e, tmp) != 0) {
        T_CHECK(0);
        return;
    }
    err = run_group(&e, &svc, recs, &cnt, &diag);
    common_failure_checks(&e, err, LV_E_NOT_READY, LV_REASON_NOT_READY, &svc,
                          recs, cnt, 5u, 6u, &diag);
    real_env_fini(&e);
    (void)t_rm_rf(tmp);
}

static void test_resolve_missing_ops_symbol(void)
{
    run_failure_case("no_ops", LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                     7u, 7u);
}

static void test_bad_ops_version(void)
{
    run_failure_case("bad_version", LV_E_TYPE_MISMATCH,
                     LV_REASON_VERSION_MISMATCH, 7u, 7u);
}

static void test_install_failure(void)
{
    run_failure_case("install_fail", LV_E_TYPE_MISMATCH,
                     LV_REASON_TYPE_MISMATCH, 7u, 7u);
}

static void test_seal_failure(void)
{
    run_failure_case("install_noop", LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE,
                     7u, 7u);
}

int main(void)
{
    int i;
    const char *kplug = kplug_dir();

    /* Every scenario needs the real seven built wrappers. */
    for (i = 0; i < (int)M1I_REQUIRED_COUNT; ++i) {
        char path[1200];
        if (snprintf(path, sizeof(path), "%s/%s", kplug,
                     k_m1i_artifact_names[i]) >= (int)sizeof(path) ||
            access(path, R_OK) != 0) {
            fprintf(stderr,
                    "real kplug .so missing (%s); build with make v111-plugins\n",
                    path);
            return 1;
        }
    }

    /* Happy path first: it loads and commits the seven materials and leaves
     * the group active for the rest of the process. The failure scenarios then
     * start fresh boot attempts in the same process, each from its own private
     * copy of the kplug directory. This proves re-initialization while a prior
     * committed group is still loaded (meta_loader/kernel_auth/constraint are
     * per-instance; the decider_cic wrapper is a per-.so-mapping singleton, so
     * each scenario loads its own copied .so mapping). If a lane regresses to
     * a process-wide singleton, the failure scenarios would fail with
     * loaded_before=0 rather than the expected counts. */
    test_happy_path();
    test_corrupt_base_checkers();
    test_corrupt_decider();
    test_missing_base_types();
    test_resolve_missing_ops_symbol();
    test_bad_ops_version();
    test_install_failure();
    test_seal_failure();
    return t_finish("m1_initial_group_real_test");
}

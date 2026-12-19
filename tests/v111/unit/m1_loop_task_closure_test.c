/* M1.D restricted-task closure: real initial materials + C direct user plugin.
 *
 * End-to-end implementation test using only the public v1.11 ABI:
 *   Stage-0 boot loads the real seven initial-material kplug_*.so from
 *   $(BUILD)/v111/kplug, then a restricted task Cell is bound with a compiled
 *   allow view + explicit kernel-default authorization + gate versions, and a
 *   C direct business user plugin (examples/v111/user_plugin_demo.c) is loaded
 *   through kplug.meta_loader and invoked only as a gate target.
 *
 * Covered: allowed admission -> target executes once -> settlement/quota;
 * default-deny and rejection classes (missing key, deny, explicit empty set,
 * per-op max, missing authorization, expired deadline, cross-mode capability,
 * unknown type tag, quota overrun) with zero callback, named reason and a
 * BLOCKED fault fact; UNKNOWN outcome -> UNKNOWN fact, no completion; parent
 * stop and task stop end admission; unload makes the target stale.
 *
 * This is implementation-side evidence; independent verification is the
 * m1-verifier probe suite (M1-P07/P08).
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>
#include <lvmps/plugin/plugin.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LVMPS_V111_BUILD_DIR
#define LVMPS_V111_BUILD_DIR "."
#endif
#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR LVMPS_V111_BUILD_DIR "/kplug"
#endif

#define C_ARENA_BYTES (16u * 1024u * 1024u)
#define C_ISSUANCE_DOMAIN 0x4D314C50ull
#define C_REALM 0x4D314C52ull
#define C_COMMIT "m1-loop-closure-image-0001"
#define C_MAX_INITIAL 8u
#define C_PATH_MAX 512u
#define C_NAME_MAX 64u

static int g_checks = 0;
static int g_fail = 0;
static char g_trace[256];

#define CHECK(cond, ...) \
    do { \
        g_checks += 1; \
        if (!(cond)) { \
            g_fail += 1; \
            (void)fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
            (void)fprintf(stderr, __VA_ARGS__); \
            (void)fprintf(stderr, "\n"); \
        } \
    } while (0)

typedef struct closure {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_boot *boot;
    lv_initial_services svc;
    lv_initial_plan plan;
    lv_initial_material_entry entries[C_MAX_INITIAL];
    lv_initial_material_desc descs[C_MAX_INITIAL];
    char artifacts[C_MAX_INITIAL][C_NAME_MAX];
    char paths[C_MAX_INITIAL][C_PATH_MAX];
    lv_artifact image_artifacts[C_MAX_INITIAL];
    lv_program_image image;
    lv_plugin_load_record initial_records[C_MAX_INITIAL];
    uint32_t initial_count;
    uint64_t base_type_version;
    uint32_t base_tag;
} closure;

static void trace_paths(void)
{
    const char *dir;

    (void)snprintf(g_trace, sizeof(g_trace), "/var/tmp/m1-loop-closure-%ld.txt",
                   (long)getpid());
    (void)unlink(g_trace);
    (void)setenv("LVMPS_DEMO_TRACE", g_trace, 1);
    (void)unsetenv("LVMPS_DEMO_INIT_FAIL");
    (void)unsetenv("LVMPS_DEMO_FINI_FAIL");
    (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
    (void)unsetenv("LVMPS_DEMO_CALL_STATUS");
    (void)unsetenv("LVMPS_DEMO_CALL_SLEEP_MS");
    dir = getenv("LVMPS_V111_KPLUG_DIR");
    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_KPLUG_DIR;
    }
    (void)setenv("LVMPS_V111_KPLUG_DIR", dir, 1);
}

static int trace_count(const char *word)
{
    FILE *f = fopen(g_trace, "r");
    char line[256];
    int n = 0;

    if (f == NULL) {
        return 0;
    }
    while (fgets(line, (int)sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0u && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[len - 1u] = '\0';
            len -= 1u;
        }
        if (strcmp(line, word) == 0) {
            n += 1;
        }
    }
    (void)fclose(f);
    return n;
}

static void example_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("LVMPS_M1_LOOP_EXAMPLE_DIR");

    if (dir == NULL || dir[0] == '\0') {
        dir = LVMPS_V111_BUILD_DIR "/examples";
    }
    (void)snprintf(out, cap, "%s/%s", dir, name);
}

static void artifact_name(const char *plugin_id, char *out, size_t cap)
{
    size_t j = 0u;
    size_t i;

    for (i = 0u; plugin_id[i] != '\0' && j + 5u < cap; ++i) {
        out[j] = plugin_id[i] == '.' ? '_' : plugin_id[i];
        j += 1u;
    }
    out[j] = '\0';
    (void)snprintf(out + j, cap - j, ".so");
}

static int closure_start(closure *c)
{
    const lv_initial_material_desc *descs = NULL;
    uint32_t n = 0u;
    uint32_t i;
    uint32_t p = 0u;
    const char *plugin_dir;
    lv_boot_config bcfg;
    lv_plugin_loader_config lcfg;
    lv_gate_config gcfg;
    lv_fault_log_config fcfg;
    lv_cell_core_config ccfg;
    lv_handle_config hcfg;
    lv_err e;

    memset(c, 0, sizeof(*c));
    plugin_dir = getenv("LVMPS_V111_KPLUG_DIR");
    if (plugin_dir == NULL || plugin_dir[0] == '\0') {
        plugin_dir = LVMPS_V111_KPLUG_DIR;
    }
    c->arena_mem = aligned_alloc(64u, C_ARENA_BYTES);
    if (c->arena_mem == NULL ||
        lvmps_arena_create(c->arena_mem, C_ARENA_BYTES, &c->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = C_ISSUANCE_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 256u;
    if (lvmps_handle_table_create(c->arena, &hcfg, &c->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = c->arena;
    ccfg.realm = C_REALM;
    ccfg.max_cells = 64u;
    if (lvmps_cell_core_create(&ccfg, &c->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
    fcfg.reserved = 16u;
    if (lvmps_fault_log_create(c->arena, &fcfg, &c->faults) != LV_OK) {
        return -1;
    }
    if (lvmps_judge_create(c->arena, &c->judge) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = c->arena;
    gcfg.handles = c->handles;
    gcfg.cells = c->cells;
    gcfg.faults = c->faults;
    gcfg.issuance_domain = C_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 16u;
    gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    if (lvmps_gate_create(&gcfg, &c->gate) != LV_OK) {
        return -1;
    }
    memset(&c->mech, 0, sizeof(c->mech));
    c->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    c->mech.struct_size = (uint32_t)sizeof(c->mech);
    c->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
        LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH | LV_MECH_FAULT_EMIT |
        LV_MECH_CLOCK_MONO | LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    c->mech.arena_alloc = lvmps_arena_alloc;
    c->mech.handle_require = lvmps_handle_require;
    c->mech.gate_admit = lvmps_gate_admit;
    c->mech.gate_finish = lvmps_gate_finish;
    c->mech.fault_emit = lvmps_fault_emit;
    c->mech.clock_mono = lvmps_clock_mono;
    c->mech.clock_wall = lvmps_clock_wall;
    c->mech.judge_decide = lvmps_judge_decide;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = c->arena;
    lcfg.cells = c->cells;
    lcfg.handles = c->handles;
    lcfg.gate = c->gate;
    lcfg.faults = c->faults;
    lcfg.judge = c->judge;
    lcfg.mechanisms = &c->mech;
    lcfg.issuance_domain = C_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 64u;
    if (lvmps_plugin_loader_create(&lcfg, &c->loader) != LV_OK) {
        return -1;
    }
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = c->arena;
    bcfg.cells = c->cells;
    bcfg.handles = c->handles;
    bcfg.loader = c->loader;
    bcfg.faults = c->faults;
    bcfg.mechanisms = &c->mech;
    bcfg.trusted_commit = C_COMMIT;
    bcfg.issuance_domain = C_ISSUANCE_DOMAIN;
    if (lvmps_boot_create(&bcfg, &c->boot) != LV_OK) {
        return -1;
    }

    e = lvmps_initial_catalog(&descs, &n);
    if (e != LV_OK || descs == NULL || n > C_MAX_INITIAL) {
        return -1;
    }
    for (i = 0u; i < n; ++i) {
        c->descs[i] = descs[i];
        if (descs[i].available == 0u || descs[i].required == 0u) {
            continue;
        }
        artifact_name(descs[i].plugin_id, c->artifacts[p],
                      sizeof(c->artifacts[p]));
        (void)snprintf(c->paths[p], sizeof(c->paths[p]), "%s/%s", plugin_dir,
                       c->artifacts[p]);
        memset(&c->entries[p], 0, sizeof(c->entries[p]));
        c->entries[p].id = descs[i].id;
        c->entries[p].artifact = c->artifacts[p];
        c->entries[p].path = c->paths[p];
        memset(&c->image_artifacts[p], 0, sizeof(c->image_artifacts[p]));
        c->image_artifacts[p].name = c->artifacts[p];
        c->image_artifacts[p].digest.algorithm = LVMPS_DIGEST_SHA256;
        c->image_artifacts[p].digest.bytes[0] = (uint8_t)(0xA0u + i);
        c->image_artifacts[p].digest.bytes[31] = (uint8_t)(0x50u + i);
        p += 1u;
    }
    if (p != LVMPS_INITIAL_M1_REQUIRED_COUNT) {
        return -1;
    }
    memset(&c->plan, 0, sizeof(c->plan));
    c->plan.struct_size = (uint32_t)sizeof(c->plan);
    c->plan.entries = c->entries;
    c->plan.entry_count = p;
    memset(&c->image, 0, sizeof(c->image));
    c->image.repo = "lv-mps-m1-loop-closure";
    c->image.commit = C_COMMIT;
    c->image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    c->image.abi_major = LVMPS_ABI_MAJOR;
    c->image.abi_minor = LVMPS_ABI_MINOR;
    c->image.abi_patch = LVMPS_ABI_PATCH;
    c->image.codec_version = LVMPS_CODEC_VERSION;
    c->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    c->image.artifacts = c->image_artifacts;
    c->image.artifact_count = p;
    c->image.manifest_root = "m1-loop-closure-manifest";
    c->image.compat_manifest = "m1-loop-closure-compat";
    c->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    return 0;
}

static lv_err closure_boot(closure *c, lv_diag *diag)
{
    lv_err e;

    e = lvmps_boot_select(c->boot, &c->image, diag);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_boot_verify_image(c->boot, diag);
    if (e != LV_OK) {
        return e;
    }
    memset(&c->svc, 0, sizeof(c->svc));
    memset(c->initial_records, 0, sizeof(c->initial_records));
    c->initial_count = 0u;
    e = lvmps_boot_load_initial_group(c->boot, &c->plan, &c->svc,
                                      c->initial_records, C_MAX_INITIAL,
                                      &c->initial_count, diag);
    if (e != LV_OK) {
        return e;
    }
    return lvmps_boot_commit(c->boot, diag);
}

static lv_err make_task(closure *c, lv_cell_id parent, uint64_t quota,
                        uint32_t max_inflight, lv_cell_id *out)
{
    lv_cell_spec spec;
    lv_err e;

    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota;
    memset(out, 0, sizeof(*out));
    e = lvmps_cell_core_add(c->cells, &spec, out);
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(c->cells, out,
                                       (uint32_t)LV_CELL_LOADING);
    }
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(c->cells, out, (uint32_t)LV_CELL_READY);
    }
    if (e == LV_OK) {
        e = lvmps_cell_core_transition(c->cells, out, (uint32_t)LV_CELL_RUNNING);
    }
    return e;
}

static lv_allow_entry allow_entry(uint32_t effect, uint32_t tag,
                                  uint32_t flags, uint64_t max_units)
{
    lv_allow_entry a;

    memset(&a, 0, sizeof(a));
    a.effect_kind = effect;
    a.target_type = tag;
    a.flags = flags;
    a.max_units = max_units;
    return a;
}

typedef struct binding {
    lv_cell_id task;
    lv_allow_binding view;
    lv_auth_binding_record auth;
    int has_auth;
    uint64_t type_version;
} binding;

/* Bind a restricted task: compile+install allow view, optional kernel-default
 * auth binding, install gate versions. entries may be NULL when count==0 (an
 * explicit empty allow set). */
static lv_err bind_task(closure *c, lv_cell_id task, const lv_allow_entry *ents,
                        uint32_t count, uint64_t type_version, int with_auth,
                        binding *out, lv_diag *diag)
{
    lv_allow_view_spec vspec;
    lv_allow_view_info vinfo;
    lv_auth_binding_record auth;
    lv_gate_versions gv;
    lv_err e;

    memset(out, 0, sizeof(*out));
    out->task = task;
    out->type_version = type_version;
    memset(&vspec, 0, sizeof(vspec));
    vspec.struct_size = (uint32_t)sizeof(vspec);
    vspec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vspec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vspec.entry_count = count;
    vspec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    vspec.entries = ents;
    memset(&vinfo, 0, sizeof(vinfo));
    e = c->svc.constraint->compile(c->svc.constraint->ctx, &vspec, &vinfo,
                                   diag);
    if (e != LV_OK) {
        return e;
    }
    e = c->svc.constraint->install(c->svc.constraint->ctx, &task,
                                   vinfo.view_id, vinfo.view_version,
                                   &out->view, diag);
    if (e != LV_OK) {
        return e;
    }
    memset(&auth, 0, sizeof(auth));
    if (with_auth) {
        auth.struct_size = (uint32_t)sizeof(auth);
        auth.kind = (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT;
        auth.task = task;
        auth.policy_version = 1u;
        auth.binding_gen = 1u;
        auth.task_gen = 1u;
        e = c->svc.kernel_auth->bind(c->svc.kernel_auth->ctx, &auth, &auth,
                                     diag);
        if (e != LV_OK) {
            return e;
        }
        out->auth = auth;
        out->has_auth = 1;
    }
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = out->view.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = with_auth ? out->auth.binding_gen : 1u;
    gv.task_gen = with_auth ? out->auth.task_gen : 1u;
    gv.type_version = type_version;
    gv.auth_version = with_auth ? out->auth.auth_version : 0u;
    gv.constraint_version = out->view.constraint_version;
    gv.disposal_version = 0u;
    return lvmps_gate_set_versions(c->gate, &task, &gv, diag);
}

static lv_err issue_target(closure *c, lv_cell_id owner, uint32_t tag,
                           uint32_t mode, lv_handle *out)
{
    lv_handle_spec spec;

    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = tag;
    spec.mode = mode;
    return lvmps_handle_issue(c->handles, &spec, out);
}

/* Invoke the loaded plugin target under the given binding. expire=1 sets the
 * deadline to now (expired). mode_override is LV_MODE_RESTRICTED normally. */
static lv_err task_invoke(closure *c, uint64_t load_id, const binding *b,
                          uint32_t tag, uint32_t units, int expire,
                          uint32_t mode_override, lv_finish_report *rep,
                          lv_diag *diag)
{
    lv_gate_target_fn fn = NULL;
    void *ctx = NULL;
    lv_handle target;
    lv_gate_request req;
    lv_mono_time now;
    lv_err e;

    memset(rep, 0, sizeof(*rep));
    e = c->svc.meta_loader->get_target(c->svc.meta_loader->ctx, load_id, &fn,
                                       &ctx, diag);
    if (e != LV_OK) {
        return e;
    }
    e = issue_target(c, b->task, tag, mode_override, &target);
    if (e != LV_OK) {
        return e;
    }
    memset(&req, 0, sizeof(req));
    e = lvmps_gate_op_id(c->gate, &req.op);
    if (e != LV_OK) {
        return e;
    }
    e = lvmps_clock_mono(&now);
    if (e != LV_OK) {
        return e;
    }
    req.actor = b->task;
    req.target = target;
    req.target_type = tag;
    req.mode = mode_override;
    req.effect_kind = (uint32_t)LV_EFFECT_NONE;
    req.reserved_units = units;
    req.deadline.ns = expire != 0 ? now.ns : now.ns + 60000000000ull;
    req.deadline.boot_generation = now.boot_generation;
    req.versions.view_epoch = b->view.view_epoch;
    req.versions.service_gen = 1u;
    req.versions.binding_gen = b->has_auth ? b->auth.binding_gen : 1u;
    req.versions.task_gen = b->has_auth ? b->auth.task_gen : 1u;
    req.versions.type_version = b->type_version;
    req.versions.auth_version = b->has_auth ? b->auth.auth_version : 0u;
    req.versions.constraint_version = b->view.constraint_version;
    req.versions.disposal_version = 0u;
    return lvmps_gate_invoke(c->gate, &req, fn, ctx, rep, diag);
}

static uint32_t fault_count(closure *c)
{
    uint32_t n = 0u;

    (void)lvmps_fault_count(c->faults, &n);
    return n;
}

static int fault_blocked_after(closure *c, uint32_t before, lv_cell_id subject,
                               lv_fault_record *out)
{
    uint32_t n = 0u;
    lv_fault_record last;

    memset(&last, 0, sizeof(last));
    (void)lvmps_fault_count(c->faults, &n);
    if (n <= before || n == 0u) {
        return 0;
    }
    if (lvmps_fault_get(c->faults, n - 1u, &last) != LV_OK) {
        return 0;
    }
    if (out != NULL) {
        *out = last;
    }
    return last.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
           last.subject.instance == subject.instance &&
           last.subject.realm == subject.realm &&
           last.mode == (uint32_t)LV_MODE_RESTRICTED &&
           last.default_disposition != 0u && last.actual_disposition != 0u;
}

static uint64_t base_memory_version(closure *c)
{
    lv_type_record trec;
    lv_diag diag;

    memset(&trec, 0, sizeof(trec));
    trec.struct_size = (uint32_t)sizeof(trec);
    lvmps_diag_clear(&diag);
    if (c->svc.type_system->get_type_by_tag(c->svc.type_system->ctx,
                                            LV_BASE_TYPE_MEMORY, 1u, &trec,
                                            &diag) != LV_OK) {
        return 0u;
    }
    c->base_tag = trec.handle_type_tag;
    return trec.type_version;
}

int main(void)
{
    closure c;
    lv_diag diag;
    lv_user_plugin_load lspec;
    lv_user_plugin_record rec;
    lv_user_plugin_record got;
    lv_cell_id task;
    binding b;
    lv_finish_report rep;
    lv_allow_entry allow;
    lv_allow_entry deny;
    lv_allow_entry other;
    lv_allow_entry limited;
    lv_fault_record fr;
    lv_gate_stats st;
    lv_type_system_stats ts;
    char ex[512];
    uint64_t type_ver;
    uint32_t tag;
    uint32_t f_before;
    int calls_before;
    lv_err e;

    trace_paths();
    lvmps_diag_clear(&diag);
    if (closure_start(&c) != 0) {
        (void)fprintf(stderr, "FAIL: closure setup (arena/handles/cells/gate)\n");
        return 1;
    }
    e = closure_boot(&c, &diag);
    CHECK(e == LV_OK && c.svc.meta_loader != NULL &&
          c.svc.kernel_auth != NULL && c.svc.type_system != NULL &&
          c.svc.constraint != NULL && c.svc.type_decider != NULL &&
          c.initial_count == LVMPS_INITIAL_M1_REQUIRED_COUNT,
          "boot group + commit: e=%s loaded=%u detail=%s", lvmps_err_name(e),
          c.initial_count, diag.detail != NULL ? diag.detail : "");
    if (e != LV_OK) {
        return 1;
    }
    memset(&ts, 0, sizeof(ts));
    ts.struct_size = (uint32_t)sizeof(ts);
    lvmps_diag_clear(&diag);
    e = c.svc.type_system->stats(c.svc.type_system->ctx, &ts, &diag);
    CHECK(e == LV_OK && ts.sealed != 0u && ts.base_type_count >= 4u,
          "type root sealed with required base types: e=%s sealed=%u base=%u",
          lvmps_err_name(e), ts.sealed, ts.base_type_count);
    type_ver = base_memory_version(&c);
    tag = c.base_tag != 0u ? c.base_tag : (uint32_t)LV_BASE_TYPE_MEMORY;
    CHECK(type_ver != 0u, "base.memory type resolvable by tag: tag=0x%x",
          tag);

    /* Load the C direct business user plugin through kplug.meta_loader. */
    example_path("user_plugin_demo.so", ex, sizeof(ex));
    memset(&lspec, 0, sizeof(lspec));
    lspec.struct_size = (uint32_t)sizeof(lspec);
    lspec.path = ex;
    lspec.expected_id = "example.user.demo";
    lspec.expected_id_hash =
        lvmps_fnv1a64("example.user.demo", strlen("example.user.demo"));
    lspec.expected_version = 1u;
    lspec.max_inflight = 4u;
    lspec.quota_units = 8u;
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    e = c.svc.meta_loader->load_user(c.svc.meta_loader->ctx, &lspec, &rec,
                                     &diag);
    CHECK(e == LV_OK && rec.state == LV_PLUGIN_ACTIVE &&
          rec.hooks == (uint32_t)LV_PLUGIN_HOOK_BUSINESS &&
          trace_count("init") == 1,
          "load C user plugin via meta_loader: e=%s state=%u detail=%s",
          lvmps_err_name(e), rec.state,
          diag.detail != NULL ? diag.detail : "");
    if (e != LV_OK) {
        return 1;
    }

    /* --- allowed task: admission, execution once, settlement, quota ------ */
    CHECK(make_task(&c, (lv_cell_id){0, 0, 0}, 2u, 4u, &task) == LV_OK,
          "task cell");
    allow = allow_entry((uint32_t)LV_EFFECT_NONE, tag, 0u, 0u);
    lvmps_diag_clear(&diag);
    e = bind_task(&c, task, &allow, 1u, type_ver, 1, &b, &diag);
    CHECK(e == LV_OK, "bind task allow+auth+versions: e=%s reason=%s",
          lvmps_err_name(e), lvmps_reason_name(diag.reason));
    if (e != LV_OK) {
        return 1;
    }
    calls_before = trace_count("call");
    e = task_invoke(&c, rec.load_id, &b, tag, 1u, 0,
                    (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
    memset(&st, 0, sizeof(st));
    (void)lvmps_gate_stats(c.gate, &st);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          rep.target_status == LV_OK && trace_count("call") == calls_before + 1 &&
          st.in_flight == 0u && st.reserved_units == 0u,
          "allowed op executes once and settles: e=%s outcome=%u calls=%d->%d in_flight=%llu reserved=%llu",
          lvmps_err_name(e), rep.outcome, calls_before, trace_count("call"),
          (unsigned long long)st.in_flight,
          (unsigned long long)st.reserved_units);
    /* second allowed op within quota after settlement */
    e = task_invoke(&c, rec.load_id, &b, tag, 2u, 0,
                    (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
    CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_PERFORMED &&
          trace_count("call") == calls_before + 2,
          "second allowed op after settlement: e=%s calls=%d",
          lvmps_err_name(e), trace_count("call"));
    /* quota overrun: 3 units on quota 2 -> E_POOL_FULL, zero callback, fact. */
    {
        int c0 = trace_count("call");
        f_before = fault_count(&c);
        e = task_invoke(&c, rec.load_id, &b, tag, 3u, 0,
                        (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
        CHECK(e == LV_E_POOL_FULL && trace_count("call") == c0 &&
              rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
              fault_blocked_after(&c, f_before, task, &fr),
              "quota overrun rejected: e=%s calls=%d->%d", lvmps_err_name(e),
              c0, trace_count("call"));
    }

    /* --- rejection classes on independently bound restricted tasks -------- */
    deny = allow_entry((uint32_t)LV_EFFECT_NONE, tag, LV_ALLOW_ENTRY_DENY, 0u);
    other = allow_entry((uint32_t)LV_EFFECT_NONE, 0x2999u, 0u, 0u);
    limited = allow_entry((uint32_t)LV_EFFECT_NONE, tag, 0u, 2u);
    {
        struct rej {
            const char *name;
            const lv_allow_entry *ent;
            uint32_t count;
            int with_auth;
            uint32_t units;
            int expire;
            uint32_t mode;
            lv_err expect_err;
            lv_reason expect_reason;
            int empty;
        } cases[6] = {
            {"missing_key", &other, 1u, 1, 0u, 0, (uint32_t)LV_MODE_RESTRICTED,
             LV_E_UNJUDGED, LV_REASON_MISSING_COVERAGE, 0},
            {"deny", &deny, 1u, 1, 0u, 0, (uint32_t)LV_MODE_RESTRICTED,
             LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, 0},
            {"empty_allow_set", NULL, 0u, 1, 0u, 0,
             (uint32_t)LV_MODE_RESTRICTED, LV_E_OUT_OF_SCOPE,
             LV_REASON_OUT_OF_SCOPE, 1},
            {"over_per_op_max", &limited, 1u, 1, 3u, 0,
             (uint32_t)LV_MODE_RESTRICTED, LV_E_OUT_OF_SCOPE,
             LV_REASON_OUT_OF_SCOPE, 0},
            {"expired", &allow, 1u, 1, 0u, 1,
             (uint32_t)LV_MODE_RESTRICTED, LV_E_LEASE_EXPIRED,
             LV_REASON_LEASE_EXPIRED, 0},
            {"missing_auth", &allow, 1u, 0, 0u, 0,
             (uint32_t)LV_MODE_RESTRICTED, LV_E_UNJUDGED,
             LV_REASON_AUTH_MISSING, 0},
        };
        uint32_t i;
        for (i = 0u; i < 6u; ++i) {
            binding rb;
            lv_cell_id rt;
            lv_allow_entry e1;
            const lv_allow_entry *ents = cases[i].ent;
            uint32_t cnt = cases[i].count;
            if (cases[i].empty) {
                e1 = allow_entry((uint32_t)LV_EFFECT_NONE, tag, 0u, 0u);
                ents = &e1; /* ignored: count 0 is an explicit empty set */
                cnt = 0u;
            }
            e = make_task(&c, (lv_cell_id){0, 0, 0}, 4u, 4u, &rt);
            if (e == LV_OK) {
                lvmps_diag_clear(&diag);
                e = bind_task(&c, rt, ents, cnt, type_ver,
                              cases[i].with_auth, &rb, &diag);
            }
            if (e != LV_OK) {
                CHECK(0, "reject %s setup: %s", cases[i].name,
                      lvmps_err_name(e));
                continue;
            }
            {
                int c0 = trace_count("call");
                uint32_t fb = fault_count(&c);
                lvmps_diag_clear(&diag);
                e = task_invoke(&c, rec.load_id, &rb, tag, cases[i].units,
                                cases[i].expire, cases[i].mode, &rep, &diag);
                CHECK(e == cases[i].expect_err &&
                      diag.reason == cases[i].expect_reason &&
                      trace_count("call") == c0 &&
                      rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
                      fault_blocked_after(&c, fb, rt, &fr),
                      "reject %s: e=%s(want %s) reason=%s(want %s) calls=%d->%d",
                      cases[i].name, lvmps_err_name(e),
                      lvmps_err_name(cases[i].expect_err),
                      lvmps_reason_name(diag.reason),
                      lvmps_reason_name(cases[i].expect_reason), c0,
                      trace_count("call"));
            }
        }
    }

    /* --- unknown type tag: type CHECK hook fails closed ------------------- */
    {
        lv_allow_entry unknown_allow =
            allow_entry((uint32_t)LV_EFFECT_NONE, 0x2AAAu, 0u, 0u);
        binding ub;
        lv_cell_id ut;
        int c0 = trace_count("call");
        uint32_t fb = fault_count(&c);
        e = make_task(&c, (lv_cell_id){0, 0, 0}, 4u, 4u, &ut);
        if (e == LV_OK) {
            lvmps_diag_clear(&diag);
            e = bind_task(&c, ut, &unknown_allow, 1u, 1u, 1, &ub, &diag);
        }
        if (e == LV_OK) {
            lvmps_diag_clear(&diag);
            e = task_invoke(&c, rec.load_id, &ub, 0x2AAAu, 0u, 0,
                            (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
        }
        CHECK(e == LV_E_UNJUDGED && trace_count("call") == c0 &&
              rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
              fault_blocked_after(&c, fb, ut, &fr),
              "unknown type tag rejected by type hook: e=%s reason=%s",
              lvmps_err_name(e), lvmps_reason_name(diag.reason));
    }

    /* --- cross-mode capability in a restricted task ----------------------- */
    {
        lv_handle utarget;
        lv_err ei = issue_target(&c, task, tag, (uint32_t)LV_MODE_UNRESTRICTED,
                                 &utarget);
        if (ei != LV_OK) {
            CHECK(ei == LV_E_OUT_OF_SCOPE,
                  "unrestricted handle for restricted owner rejected: %s",
                  lvmps_err_name(ei));
        } else {
            int c0 = trace_count("call");
            uint32_t fb = fault_count(&c);
            lvmps_diag_clear(&diag);
            e = task_invoke(&c, rec.load_id, &b, tag, 0u, 0,
                            (uint32_t)LV_MODE_UNRESTRICTED, &rep, &diag);
            /* The attempted capability's mode is unrestricted, so the fault
             * fact records the attempted mode; only the subject/phase and
             * non-zero dispositions are common with other blocks. */
            {
                lv_fault_record last;
                uint32_t fnow = 0u;
                memset(&last, 0, sizeof(last));
                (void)lvmps_fault_count(c.faults, &fnow);
                if (fnow > fb) {
                    (void)lvmps_fault_get(c.faults, fnow - 1u, &last);
                }
                CHECK(e == LV_E_OUT_OF_SCOPE && trace_count("call") == c0 &&
                      rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
                      fnow > fb &&
                      last.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                      last.subject.instance == task.instance &&
                      last.default_disposition != 0u &&
                      last.actual_disposition != 0u,
                      "cross-mode capability rejected: e=%s reason=%s calls=%d->%d phase=%u mode=%u",
                      lvmps_err_name(e), lvmps_reason_name(diag.reason), c0,
                      trace_count("call"), last.phase, last.mode);
            }
        }
    }

    /* --- UNKNOWN outcome: UNKNOWN fact, not completion -------------------- */
    {
        lv_cell_id utask;
        binding ub;
        lv_gate_stats st2;
        int c0 = trace_count("call");
        uint32_t fb = fault_count(&c);
        e = make_task(&c, (lv_cell_id){0, 0, 0}, 4u, 4u, &utask);
        if (e == LV_OK) {
            e = bind_task(&c, utask, &allow, 1u, type_ver, 1, &ub, &diag);
        }
        (void)setenv("LVMPS_DEMO_CALL_OUTCOME", "unknown", 1);
        if (e == LV_OK) {
            lvmps_diag_clear(&diag);
            e = task_invoke(&c, rec.load_id, &ub, tag, 0u, 0,
                            (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
        }
        (void)unsetenv("LVMPS_DEMO_CALL_OUTCOME");
        memset(&st2, 0, sizeof(st2));
        (void)lvmps_gate_stats(c.gate, &st2);
        CHECK(e == LV_OK && rep.outcome == (uint32_t)LV_FINISH_UNKNOWN &&
              trace_count("call") == c0 + 1 && st2.in_flight == 0u &&
              fault_count(&c) == fb + 1u &&
              lvmps_fault_get(c.faults, fault_count(&c) - 1u, &fr) == LV_OK &&
              fr.phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN,
              "UNKNOWN outcome records UNKNOWN fact: e=%s outcome=%u calls=%d->%d phase=%u",
              lvmps_err_name(e), rep.outcome, c0, trace_count("call"),
              fr.phase);
    }

    /* --- parent stop blocks child admission; task stop ends admission ----- */
    {
        binding cb;
        lv_cell_id p2;
        lv_cell_id ch;
        int c0;
        uint32_t fb;
        e = make_task(&c, (lv_cell_id){0, 0, 0}, 8u, 8u, &p2);
        if (e == LV_OK) {
            e = make_task(&c, p2, 4u, 4u, &ch);
        }
        if (e == LV_OK) {
            e = bind_task(&c, ch, &allow, 1u, type_ver, 1, &cb, &diag);
        }
        if (e == LV_OK) {
            e = lvmps_cell_core_transition(c.cells, &p2,
                                           (uint32_t)LV_CELL_DRAINING);
        }
        c0 = trace_count("call");
        fb = fault_count(&c);
        lvmps_diag_clear(&diag);
        if (e == LV_OK) {
            e = task_invoke(&c, rec.load_id, &cb, tag, 0u, 0,
                            (uint32_t)LV_MODE_RESTRICTED, &rep, &diag);
        }
        CHECK(e == LV_E_DRAINING || e == LV_E_DESTROYED,
              "parent stop blocks child admission: e=%s", lvmps_err_name(e));
        CHECK(trace_count("call") == c0 &&
              rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
              fault_blocked_after(&c, fb, ch, &fr),
              "parent-stop rejection has zero call + BLOCKED fact: calls=%d->%d",
              c0, trace_count("call"));
    }
    {
        binding sb;
        lv_cell_id stask;
        lv_err e1;
        lv_err e2;
        lv_err e3;
        lv_err e4;
        lv_err e5;
        int c0;
        e = make_task(&c, (lv_cell_id){0, 0, 0}, 4u, 4u, &stask);
        if (e == LV_OK) {
            e = bind_task(&c, stask, &allow, 1u, type_ver, 1, &sb, &diag);
        }
        c0 = trace_count("call");
        e1 = e == LV_OK ? lvmps_cell_core_transition(
                              c.cells, &stask, (uint32_t)LV_CELL_DRAINING)
                        : e;
        lvmps_diag_clear(&diag);
        e2 = e1 == LV_OK ? task_invoke(&c, rec.load_id, &sb, tag, 0u, 0,
                                       (uint32_t)LV_MODE_RESTRICTED, &rep,
                                       &diag)
                         : e1;
        e3 = e1 == LV_OK ? lvmps_cell_core_transition(
                               c.cells, &stask, (uint32_t)LV_CELL_DRAINED)
                         : e1;
        e4 = e3 == LV_OK ? lvmps_cell_core_transition(
                               c.cells, &stask, (uint32_t)LV_CELL_DESTROYED)
                         : e3;
        lvmps_diag_clear(&diag);
        e5 = e4 == LV_OK ? task_invoke(&c, rec.load_id, &sb, tag, 0u, 0,
                                       (uint32_t)LV_MODE_RESTRICTED, &rep,
                                       &diag)
                         : e4;
        CHECK(e1 == LV_OK && e2 == LV_E_DRAINING &&
              (e5 == LV_E_DESTROYED || e5 == LV_E_STALE_HANDLE) &&
              trace_count("call") == c0 &&
              rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED,
              "stopped task never admits: drain=%s during=%s destroy=%s after=%s calls=%d->%d",
              lvmps_err_name(e1), lvmps_err_name(e2), lvmps_err_name(e4),
              lvmps_err_name(e5), c0, trace_count("call"));
    }

    /* --- unload: fini runs, target becomes stale -------------------------- */
    {
        lv_gate_target_fn fn = NULL;
        void *ctx = NULL;
        int fini_before = trace_count("fini");
        e = c.svc.meta_loader->unload_user(c.svc.meta_loader->ctx,
                                           rec.load_id, &diag);
        CHECK(e == LV_OK && trace_count("fini") == fini_before + 1,
              "unload user plugin: e=%s fini=%d", lvmps_err_name(e),
              trace_count("fini"));
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        e = c.svc.meta_loader->get_user(c.svc.meta_loader->ctx, rec.load_id,
                                        &got, &diag);
        CHECK(e == LV_OK && got.state == LV_PLUGIN_UNLOADED,
              "unloaded record state: e=%s state=%u", lvmps_err_name(e),
              got.state);
        e = c.svc.meta_loader->get_target(c.svc.meta_loader->ctx,
                                          rec.load_id, &fn, &ctx, &diag);
        CHECK(e == LV_E_STALE_HANDLE && fn == NULL,
              "target stale after unload: %s", lvmps_err_name(e));
    }

    (void)unlink(g_trace);
    (void)printf("m1_loop_task_closure_test: checks=%d failed=%d loaded=%u\n",
                 g_checks, g_fail, c.initial_count);
    return g_fail == 0 ? 0 : 1;
}

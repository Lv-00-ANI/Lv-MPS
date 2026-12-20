/* lv-MPS v1.11 public contract: initial material catalogue and M1 startup.
 *
 * Layer: kernel (Stage-0 boot / trusted initial material group). Maturity: M1
 * initial material list, dependency-ordered group loading, base-root wiring and
 * service open; kernel update/A1-A3/old-generation retention are M6c.
 *
 * Initial materials are kernel C plugins loaded from the trusted ProgramImage;
 * they are not proven by candidate rules and are not user-replaceable. M1
 * requires exactly seven loadable materials in this dependency order:
 *
 *   1 kplug.meta_loader   (none)
 *   2 kplug.kernel_auth   (meta_loader)
 *   3 kplug.type_system   (kernel_auth)
 *   4 kplug.decider_cic   (type_system)
 *   5 kplug.base_checkers (decider_cic)
 *   6 kplug.base_types    (base_checkers)
 *   7 kplug.constraint    (base_types, kernel_auth)
 *
 * kplug.boot_update is in the catalogue as a reserved initial/boot-update
 * material for M6c; it is not part of the M1 required startup group and a M1
 * plan containing it is rejected. base_checkers precedes base_types so that
 * the base-root checkers exist when base types bind them; type_system is
 * loaded before decider_cic, and base installation/seal happens after all
 * seven are loaded (during group load).
 *
 * Plan and load rules (M1):
 *   - lv_initial_plan entries are ordered; the order must satisfy the
 *     catalogue dependency partial order (it is the canonical order above) and
 *     must contain every required M1 material exactly once. Unknown, duplicate,
 *     reserved/unavailable or missing entries are rejected; no reordering is
 *     performed.
 *   - each entry names an artifact that must be listed in the selected
 *     ProgramImage.artifacts (by name) and a resolved filesystem path. M1 does
 *     not verify artifact content digests (M6b) and never loads an uncommitted
 *     working tree; the artifact/path mapping is supplied by the Stage-0 host
 *     or verifier.
 *   - group loading is only allowed in the STAGING stage after
 *     lvmps_boot_verify_image. Each material is loaded through the kernel
 *     loader with its catalogue plugin_id/hash/expected_version.
 *   - after all seven are loaded the group loader resolves each plugin's
 *     service ops symbol (see LVMPS_*_OPS_SYMBOL), installs the base checkers
 *     and base types into the type system, seals the type system and fills
 *     lv_initial_services. If any step fails (validation, load, init, symbol
 *     resolution, base install, seal), the boot attempt becomes FAILED, all
 *     materials already loaded by this attempt are unloaded in reverse order
 *     (fini/Cell cleanup), no service bundle is returned and no ACTIVE state is
 *     reported. out_count is set to the number of materials that loaded before
 *     the failure (0 if validation/no load happened) and out_records contains
 *     those records when space allows.
 *   - a successful group load leaves the boot attempt in STAGING with all
 *     seven materials ACTIVE; lvmps_boot_commit then completes CHECKED ->
 *     COMMITTED -> ACTIVE. The returned services remain valid until abort or
 *     unload; after commit the caller drives type/constraint/auth/meta services
 *     through the ops pointers.
 *
 * Wiring contract for the host (M1): create CellCore, handle table, fault log,
 * judge, gate and kernel plugin loader before boot; pass the judge/gate/cells/
 * handles/faults/arena to the loader config (initial materials receive them via
 * lv_kernel_plugin_env). The gate must have max_hooks >= 3 (type CHECK,
 * constraint CHECK, kernel-auth AUTH; fast hooks) and required_hook_kinds
 * including LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH; the judge must be
 * available so kplug.decider_cic can bind LV_JUDGE_TYPE. A missing decider or
 * missing hook fails closed. An M1 restricted-task admission loop uses
 * LV_EFFECT_NONE (default disposition = block + fault fact, M0 gate/fault);
 * STATE/EXTERNAL effects still require a disposal reference/version/hook and
 * are M6a.
 *
 * Service symbols exported by the initial materials:
 *   meta_loader   -> LVMPS_META_LOADER_OPS_SYMBOL   (lvmps_meta_loader_ops_v1)
 *   kernel_auth   -> LVMPS_KERNEL_AUTH_OPS_SYMBOL   (lvmps_kernel_auth_ops_v1)
 *   type_system   -> LVMPS_TYPE_SYSTEM_OPS_SYMBOL   (lvmps_type_system_ops_v1)
 *   decider_cic   -> LVMPS_DECIDER_CIC_SYMBOL       (lvmps_decider_cic_v1)
 *   base_checkers -> LVMPS_BASE_CHECKERS_OPS_SYMBOL (lvmps_base_checkers_ops_v1)
 *   base_types    -> LVMPS_BASE_TYPES_OPS_SYMBOL    (lvmps_base_types_ops_v1)
 *   constraint    -> LVMPS_CONSTRAINT_OPS_SYMBOL    (lvmps_constraint_ops_v1)
 * Each symbol is a zero-argument function returning a pointer to the ops
 * structure (or const lv_decider for decider_cic), following the existing
 * lvmps_*_entry_fn convention. base_checkers/base_types ops expose
 * install(ops, type_system, diag) called by the group loader during wiring.
 *
 * Startup order summary: verify image -> load group (all seven, in order) ->
 * wire base root + seal -> commit. Failure of any step leaves no ACTIVE boot
 * and no usable half-initialized root.
 */
#ifndef LVMPS_KERNEL_INITIAL_H
#define LVMPS_KERNEL_INITIAL_H

#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_INITIAL_API_VERSION 1u
#define LVMPS_INITIAL_M1_REQUIRED_COUNT 7u
#define LVMPS_DECIDER_CIC_SYMBOL "lvmps_decider_cic_v1"
#define LVMPS_BASE_CHECKERS_OPS_SYMBOL "lvmps_base_checkers_ops_v1"
#define LVMPS_BASE_TYPES_OPS_SYMBOL "lvmps_base_types_ops_v1"

typedef enum lv_initial_material_id {
    LV_INIT_META_LOADER = 1,
    LV_INIT_KERNEL_AUTH = 2,
    LV_INIT_TYPE_SYSTEM = 3,
    LV_INIT_DECIDER_CIC = 4,
    LV_INIT_BASE_CHECKERS = 5,
    LV_INIT_BASE_TYPES = 6,
    LV_INIT_CONSTRAINT = 7,
    LV_INIT_BOOT_UPDATE = 8, /* reserved initial/boot-update material, M6c */
    /* ---- M10 C6 (appended): full kernel plugin manifest ids ---- */
    LV_INIT_PROTOCOL_SYSTEM = 9,
    LV_INIT_LIFECYCLE = 10,
    LV_INIT_SLOTS_HANDOVER = 11,
    LV_INIT_DEPS = 12,
    LV_INIT_CONTROL = 13,
    LV_INIT_EFFECTS = 14,
    LV_INIT_OUTBOX = 15,
    LV_INIT_FAULTS = 16,
    LV_INIT_STORE = 17,
    LV_INIT_RECOVERY = 18,
    LV_INIT_ARTIFACT = 19,
    LV_INIT_DIAG = 20,
    LV_INIT_BRIDGE = 21,
    LV_INIT_BRIDGE_PYTHON = 22,
    LV_INIT_RESOURCE = 23,   /* kplug.resource (ownership), lands with WP-10 */
    LV_INIT_SCHEDULER = 24,  /* kplug.scheduler, later work package */
    LV_INIT_VERIFY_HOOKS = 25 /* optional verification/test-only deployment plugin */
} lv_initial_material_id;

/* Catalogue entry. depends_on lists catalogue IDs that must appear earlier in
 * the plan. ops_symbol is the service entry symbol (NULL when none);
 * available == 0 marks a reserved (not loadable in the current milestone)
 * material. */
typedef struct lv_initial_material_desc {
    uint32_t id;
    uint32_t required;         /* 1 = required in the M1 initial root */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t expected_version; /* exact non-zero loader expectation */
    uint32_t available;        /* 1 = implemented/loadable; 0 = reserved */
    const uint32_t *depends_on;
    uint32_t dependency_count;
    const char *ops_symbol;
    uint32_t flags;
} lv_initial_material_desc;

/* Return the static initial material catalogue (power-of-two order above).
 * Out pointers must be non-NULL. */
lv_err lvmps_initial_catalog(const lv_initial_material_desc **out_entries,
                             uint32_t *out_count);

typedef struct lv_initial_material_entry {
    uint32_t id;    /* lv_initial_material_id */
    uint32_t flags; /* must be 0 */
    const char *artifact; /* artifact name in ProgramImage.artifacts */
    const char *path;     /* resolved artifact path; borrowed for the attempt */
} lv_initial_material_entry;

typedef struct lv_initial_plan {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const lv_initial_material_entry *entries;
    uint32_t entry_count;
    uint32_t reserved;
} lv_initial_plan;

/* Validate a plan against the catalogue and (when image != NULL) the image
 * artifact list. Does not load anything and has no side effects. image may be
 * NULL to check ordering/completeness only. Returns LV_OK or:
 *   bad arguments/bad struct_size/flags -> LV_E_INTERNAL
 *   missing required, unknown/duplicate/reserved/unavailable entry, dependency
 *   order violation, empty artifact/path, artifact not in image
 *                                     -> LV_E_OUT_OF_SCOPE
 *     (reason MISSING_COVERAGE or OUT_OF_SCOPE; detail names the entry) */
lv_err lvmps_initial_plan_validate(const lv_initial_plan *plan,
                                   const lv_program_image *image,
                                   lv_diag *out_diag);

/* Base material install ops. Each base plugin builds its checker/type set in
 * its own init and installs it into the type system when the group loader
 * calls install(); install must be called exactly once before seal. */
typedef struct lv_base_checkers_ops {
    uint32_t api_version; /* LVMPS_INITIAL_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*install)(void *ctx, const lv_type_system_ops *type_system,
                      lv_diag *diag);
} lv_base_checkers_ops;

typedef struct lv_base_types_ops {
    uint32_t api_version; /* LVMPS_INITIAL_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*install)(void *ctx, const lv_type_system_ops *type_system,
                      lv_diag *diag);
} lv_base_types_ops;

/* Service bundle opened by a successful group load. All pointers are borrowed
 * and remain valid while the initial material plugins stay loaded. type_decider
 * is the decider exported by kplug.decider_cic for observation; callers must
 * not bind it elsewhere or invoke it directly for governed decisions. */
typedef struct lv_initial_services {
    uint32_t api_version; /* LVMPS_INITIAL_API_VERSION */
    uint32_t struct_size;
    const lv_meta_loader_ops *meta_loader;
    const lv_kernel_auth_ops *kernel_auth;
    const lv_type_system_ops *type_system;
    const lv_constraint_ops *constraint;
    const lv_decider *type_decider;
    uint32_t loaded_count;
    uint32_t reserved;
} lv_initial_services;

/* Load the M1 initial material group in plan order and open its services.
 * Preconditions: boot in STAGING after verify_image; out_services and
 * out_count non-NULL; out_records NULL with out_cap == 0, or out_cap >=
 * entry_count. On success returns LV_OK, fills out_count = entry_count and
 * out_records[0..entry_count-1] in load order, and returns the services.
 * On failure returns the first error, leaves out_services zeroed, sets the
 * boot attempt to FAILED and unloads everything loaded by this call in reverse
 * order (existing boot abort/cleanup semantics); out_count is the number of
 * materials loaded before failure and out_records holds those records. */
lv_err lvmps_boot_load_initial_group(lv_boot *boot,
                                     const lv_initial_plan *plan,
                                     lv_initial_services *out_services,
                                     lv_plugin_load_record *out_records,
                                     size_t out_cap, uint32_t *out_count,
                                     lv_diag *out_diag);

/* ==========================================================================
 * M10 C6 additive contract: kernel plugin manifest and loaded snapshot.
 *
 * D1/T5 section 3.0 lists the kernel C plugins. Besides the seven M1 initial
 * materials and kplug.boot_update, the following kernel components are
 * declared as real kernel C plugins (wrappers, loaded through the real
 * loader with a load record and Cell identity): protocol_system, lifecycle,
 * slots_handover, deps, control, effects, outbox, faults, store, recovery,
 * artifact, diag, bridge, bridge_python, resource (WP-10), scheduler (later),
 * and optional verify_hooks (verification/test deployments only).
 *
 * Manifest = the declared kernel plugin set. Each entry names the plugin id,
 * its exact expected loader version and, when it exports one, its service ops
 * symbol. The full T5 manifest is declared here; wrapper availability is
 * marked with flags. REQUIRED|AVAILABLE entries must each have exactly one
 * ACTIVE load record with matching identity/version and a Cell in the loaded
 * snapshot for manifest_ok to be 1. Entries without REQUIRED are declared but
 * deferred (resource until WP-10, scheduler later); OPTIONAL entries
 * (verify_hooks) are not required and must not be present in a production
 * manifest=loaded comparison.
 *
 * The fixed point and supply primitives are unchanged: this API only declares
 * and observes kernel plugins; it adds no fixed point, no loading privilege
 * and no user-replaceable entry. kplug.outbox/faults/kernel_auth/base_types/
 * base_checkers/type_system stay kernel material and user plugins cannot
 * replace them.
 *
 * Error mapping (closed lv_err/lv_reason set; still no new codes):
 *   NULL out args / bad manifest pointers     -> LV_E_INTERNAL
 *   loaded_snapshot: unknown/absent loader    -> LV_E_INTERNAL
 *   loaded_snapshot: cap too small            -> LV_E_ARENA_FULL with
 *                                                *out_count = total records
 *                                                (fills cap entries)
 *   manifest_check: NULL args                 -> LV_E_INTERNAL
 *   manifest_check returns LV_OK when the comparison completed, even when
 *   out->manifest_ok == 0 (inspect counters/first_error); it returns a loader
 *   error only if the snapshot could not be enumerated. A missing/mismatched
 *   required plugin, unlisted loaded plugin or duplicate record makes
 *   manifest_ok 0 and is NEVER reported as a pass.
 * ========================================================================== */

#define LVMPS_KPLUG_MANIFEST_API_VERSION 1u

typedef enum lv_kernel_plugin_class {
    LV_KPLUG_CLASS_INITIAL_ROOT = 1,  /* the seven M1 required initial materials */
    LV_KPLUG_CLASS_BOOT_UPDATE = 2,   /* kplug.boot_update */
    LV_KPLUG_CLASS_KERNEL_PLUGIN = 3, /* other kernel C plugins (wrappers) */
    LV_KPLUG_CLASS_OPTIONAL_VERIFY = 4/* verify_hooks only; never production-required */
} lv_kernel_plugin_class;

enum {
    LV_KPLUG_MANIFEST_FLAG_NONE = 0,
    LV_KPLUG_MANIFEST_FLAG_REQUIRED = 1u << 0,  /* must be loaded ACTIVE for manifest_ok */
    LV_KPLUG_MANIFEST_FLAG_AVAILABLE = 1u << 1, /* wrapper exists/loadable in this contract */
    LV_KPLUG_MANIFEST_FLAG_OPTIONAL = 1u << 2,  /* verification/test-only; not required */
    LV_KPLUG_MANIFEST_FLAG_MERGED_SO = 1u << 3, /* may share a .so artifact but is still separately registered/loaded with its own identity/Cell */
    LV_KPLUG_MANIFEST_FLAG_RESERVED_MASK = ~0x0Fu
};

/* Static manifest entry. plugin_id is a static string ("kplug.<name>");
 * plugin_id_hash = FNV-1a 64 of plugin_id; expected_version is the exact
 * loader version (non-zero). ops_symbol is the service entry symbol
 * (LVMPS_*_OPS_SYMBOL or LVMPS_BRIDGE_SYMBOL) or NULL when the wrapper has no
 * separate public service ops symbol (diag/scheduler/verify_hooks). depends_on
 * is a static array of lv_initial_material_id values that must be loaded
 * earlier (declarative dependency order). Artifact name is the wrapper .so
 * artifact (or the merged artifact when MERGED_SO is set). */
typedef struct lv_kernel_plugin_manifest_entry {
    uint32_t struct_size;
    uint32_t id;              /* lv_initial_material_id */
    uint32_t plugin_class;    /* lv_kernel_plugin_class */
    uint32_t flags;           /* LV_KPLUG_MANIFEST_FLAG_* */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t expected_version;
    uint32_t reserved;
    const char *artifact_name;
    const char *ops_symbol;   /* may be NULL */
    const uint32_t *depends_on;
    uint32_t dependency_count;
    uint32_t reserved2;
} lv_kernel_plugin_manifest_entry;

/* Return the static kernel plugin manifest (declared set, canonical order by
 * id). Out pointers must be non-NULL. */
lv_err lvmps_kernel_plugin_manifest(
    const lv_kernel_plugin_manifest_entry **out_entries, uint32_t *out_count);

enum {
    LV_KPLUG_LOADED_FLAG_NONE = 0,
    LV_KPLUG_LOADED_FLAG_UNLISTED = 1u << 0,        /* loaded plugin id not in manifest */
    LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH = 1u << 1,/* loaded version != manifest expected */
    LV_KPLUG_LOADED_FLAG_ID_MISMATCH = 1u << 2,     /* manifest id/hash mismatch */
    LV_KPLUG_LOADED_FLAG_DUPLICATE = 1u << 3        /* more than one load record for the manifest id */
};

/* Observed loaded kernel plugin record (from the real plugin loader; includes
 * failed/unloaded attempts). id is the matching manifest id, or 0 for an
 * unlisted plugin. manifest_matches is 1 iff listed with matching id/hash/
 * version/kind. state is lv_plugin_state; cell/load_id are the real loader
 * record's Cell and load id. plugin_id points to loader-owned storage. */
typedef struct lv_kernel_plugin_loaded_entry {
    uint32_t struct_size;
    uint32_t id;               /* lv_initial_material_id or 0 if unlisted */
    uint32_t state;            /* lv_plugin_state */
    uint32_t flags;            /* LV_KPLUG_LOADED_FLAG_* */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t kind;
    uint64_t load_id;
    lv_cell_id cell;
    uint32_t manifest_expected_version;
    uint32_t manifest_matches;
    lv_err last_error;
    uint32_t reason;
} lv_kernel_plugin_loaded_entry;

/* Enumerate all loader records (including failed attempts) as loaded snapshot
 * entries. If cap is too small, fills cap entries, sets *out_count to the
 * total and returns LV_E_ARENA_FULL. With out == NULL, cap must be 0 (count
 * query) and *out_count receives the total, LV_OK. */
lv_err lvmps_kernel_plugin_loaded_snapshot(
    const lv_plugin_loader *loader, lv_kernel_plugin_loaded_entry *out,
    uint32_t cap, uint32_t *out_count, lv_diag *diag);

/* Manifest vs loaded comparison report. Counts are authoritative:
 *   manifest_count            manifest entries
 *   manifest_required         entries with REQUIRED flag
 *   loaded_count              all loader records (incl. failed attempts)
 *   matched                   manifest entries with a matching ACTIVE load record
 *   missing                   REQUIRED entries with zero load records
 *   not_active                REQUIRED entries with load record(s) but none ACTIVE
 *   mismatched                load records whose identity/version does not match the manifest
 *   unlisted                  load records whose plugin id is not in the manifest
 *   duplicate                 extra load records for the same manifest id
 *   optional_loaded           OPTIONAL manifest entries loaded ACTIVE
 * manifest_ok is 1 iff missing==0 && not_active==0 && mismatched==0 &&
 * unlisted==0 && duplicate==0 && matched==manifest_required. first_error and
 * reason name the first failing category (LV_OK / NONE when manifest_ok==1).
 * diag.detail names the offending plugin id (borrowed, stable until the next
 * loader operation) when available. */
typedef struct lv_kernel_plugin_manifest_check {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t manifest_ok;
    uint32_t manifest_count;
    uint32_t manifest_required;
    uint32_t loaded_count;
    uint32_t matched;
    uint32_t missing;
    uint32_t not_active;
    uint32_t mismatched;
    uint32_t unlisted;
    uint32_t duplicate;
    uint32_t optional_loaded;
    lv_err first_error;
    lv_reason reason;
    uint32_t first_missing_id;
    uint32_t reserved;
    lv_diag diag;
    const char *first_missing_plugin; /* borrowed from manifest or NULL */
    const char *first_unlisted_plugin; /* loader-owned or NULL */
    uint64_t reserved2;
} lv_kernel_plugin_manifest_check;

/* Compare the declared kernel plugin manifest with the real loader records.
 * Returns LV_OK when the comparison completed (check out->manifest_ok);
 * invalid arguments -> LV_E_INTERNAL. Never loads/unloads anything. */
lv_err lvmps_kernel_plugin_manifest_check(
    const lv_plugin_loader *loader, lv_kernel_plugin_manifest_check *out,
    lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_INITIAL_H */

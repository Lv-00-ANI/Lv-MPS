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
    LV_INIT_BOOT_UPDATE = 8 /* reserved initial/boot-update material, M6c */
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

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_INITIAL_H */

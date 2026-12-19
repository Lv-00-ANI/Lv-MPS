/* lv-MPS v1.11 initial material catalogue and plan validation (M1).
 *
 * Implements the read-only parts of kernel/initial.h:
 *   - lvmps_initial_catalog: the static catalogue of initial kernel materials
 *     in dependency order (seven M1 required/loadable entries plus the
 *     reserved kplug.boot_update entry for M6c);
 *   - lvmps_initial_plan_validate: side-effect-free plan validation against
 *     the catalogue dependency partial order, completeness, artifact/path
 *     presence and (when image != NULL) membership in the selected
 *     ProgramImage artifact list.
 *
 * The catalogue dependency order is also the canonical M1 order:
 *   meta_loader -> kernel_auth -> type_system -> decider_cic ->
 *   base_checkers -> base_types -> constraint
 * No reordering is performed; a plan whose entries do not satisfy every
 * dependency edge is rejected. An M1 plan containing the reserved
 * kplug.boot_update entry is rejected (it belongs to M6c).
 *
 * Identity hashes are FNV-1a 64 of plugin_id (lvmps_fnv1a64); the unit tests
 * recompute them from the catalogue's plugin_id strings.
 */
#include <lvmps/common.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>

#include "internal/initial/initial_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* --------------------------------------------------------- dependency lists */

static const uint32_t k_dep_meta_loader[] = {LV_INIT_META_LOADER};
static const uint32_t k_dep_kernel_auth[] = {LV_INIT_KERNEL_AUTH};
static const uint32_t k_dep_type_system[] = {LV_INIT_TYPE_SYSTEM};
static const uint32_t k_dep_decider_cic[] = {LV_INIT_DECIDER_CIC};
static const uint32_t k_dep_base_checkers[] = {LV_INIT_BASE_CHECKERS};
static const uint32_t k_dep_base_types_auth[] = {LV_INIT_BASE_TYPES,
                                                 LV_INIT_KERNEL_AUTH};
static const uint32_t k_dep_boot_update[] = {LV_INIT_KERNEL_AUTH,
                                              LV_INIT_TYPE_SYSTEM,
                                              LV_INIT_CONSTRAINT};

/* ------------------------------------------------------------------ catalogue */

static const lv_initial_material_desc k_catalog[LVMPS_INITIAL_CATALOG_MAX] = {
    {
        .id = (uint32_t)LV_INIT_META_LOADER,
        .required = 1u,
        .plugin_id = "kplug.meta_loader",
        .plugin_id_hash = UINT64_C(0x1b9fd8e2a61451fd),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = NULL,
        .dependency_count = 0u,
        .ops_symbol = LVMPS_META_LOADER_OPS_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_KERNEL_AUTH,
        .required = 1u,
        .plugin_id = "kplug.kernel_auth",
        .plugin_id_hash = UINT64_C(0xf04b5d7ad3765230),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_meta_loader,
        .dependency_count = 1u,
        .ops_symbol = LVMPS_KERNEL_AUTH_OPS_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_TYPE_SYSTEM,
        .required = 1u,
        .plugin_id = "kplug.type_system",
        .plugin_id_hash = UINT64_C(0x972a2cfc1c54e1a0),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_kernel_auth,
        .dependency_count = 1u,
        .ops_symbol = LVMPS_TYPE_SYSTEM_OPS_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_DECIDER_CIC,
        .required = 1u,
        .plugin_id = "kplug.decider_cic",
        .plugin_id_hash = UINT64_C(0x8494e549f1a772ac),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_type_system,
        .dependency_count = 1u,
        .ops_symbol = LVMPS_DECIDER_CIC_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_BASE_CHECKERS,
        .required = 1u,
        .plugin_id = "kplug.base_checkers",
        .plugin_id_hash = UINT64_C(0xb6fc18b2397cf762),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_decider_cic,
        .dependency_count = 1u,
        .ops_symbol = LVMPS_BASE_CHECKERS_OPS_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_BASE_TYPES,
        .required = 1u,
        .plugin_id = "kplug.base_types",
        .plugin_id_hash = UINT64_C(0xeb3024a1cfa0fb43),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_base_checkers,
        .dependency_count = 1u,
        .ops_symbol = LVMPS_BASE_TYPES_OPS_SYMBOL,
        .flags = 0u
    },
    {
        .id = (uint32_t)LV_INIT_CONSTRAINT,
        .required = 1u,
        .plugin_id = "kplug.constraint",
        .plugin_id_hash = UINT64_C(0x4ccdf96f26799ceb),
        .expected_version = 1u,
        .available = 1u,
        .depends_on = k_dep_base_types_auth,
        .dependency_count = 2u,
        .ops_symbol = LVMPS_CONSTRAINT_OPS_SYMBOL,
        .flags = 0u
    },
    {
        /* Reserved initial/boot-update material for M6c: catalogued but not
         * loadable in M1, hence required == 0 and available == 0. Its
         * dependencies are the current kernel materials it would update. */
        .id = (uint32_t)LV_INIT_BOOT_UPDATE,
        .required = 0u,
        .plugin_id = "kplug.boot_update",
        .plugin_id_hash = UINT64_C(0xf51a7e6b47903168),
        .expected_version = 1u,
        .available = 0u,
        .depends_on = k_dep_boot_update,
        .dependency_count = 3u,
        .ops_symbol = NULL,
        .flags = 0u
    }
};

/* ------------------------------------------------------------ diagnostics */

lv_err lvmps_initial_internal_fail(lv_diag *out_diag, lv_err err,
                                   lv_reason reason, const char *detail)
{
    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
        out_diag->status = err;
        out_diag->reason = reason;
        out_diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
        out_diag->flags = 0u;
        out_diag->component_version = LVMPS_INITIAL_COMPONENT_VERSION;
        out_diag->line = 0u;
        out_diag->component = LVMPS_INITIAL_COMPONENT;
        out_diag->detail = detail;
        out_diag->location = NULL;
    }
    return err;
}

/* --------------------------------------------------------------- lookups */

const lv_initial_material_desc *lvmps_initial_internal_catalog(
    uint32_t *out_count)
{
    if (out_count != NULL) {
        *out_count = (uint32_t)LVMPS_INITIAL_CATALOG_MAX;
    }
    return k_catalog;
}

const lv_initial_material_desc *lvmps_initial_internal_desc(uint32_t id)
{
    size_t i;

    for (i = 0u; i < (size_t)LVMPS_INITIAL_CATALOG_MAX; ++i) {
        if (k_catalog[i].id == id) {
            return &k_catalog[i];
        }
    }
    return NULL;
}

/* Per-entry diagnostic details. Each string names the material so a rejected
 * plan reports which entry violated the contract. */
static const char *const k_detail_missing[LVMPS_INITIAL_CATALOG_MAX] = {
    "missing required initial material: kplug.meta_loader",
    "missing required initial material: kplug.kernel_auth",
    "missing required initial material: kplug.type_system",
    "missing required initial material: kplug.decider_cic",
    "missing required initial material: kplug.base_checkers",
    "missing required initial material: kplug.base_types",
    "missing required initial material: kplug.constraint",
    "missing required initial material: kplug.boot_update"
};

static const char *const k_detail_duplicate[LVMPS_INITIAL_CATALOG_MAX] = {
    "duplicate initial material in plan: kplug.meta_loader",
    "duplicate initial material in plan: kplug.kernel_auth",
    "duplicate initial material in plan: kplug.type_system",
    "duplicate initial material in plan: kplug.decider_cic",
    "duplicate initial material in plan: kplug.base_checkers",
    "duplicate initial material in plan: kplug.base_types",
    "duplicate initial material in plan: kplug.constraint",
    "duplicate initial material in plan: kplug.boot_update"
};

static const char *const k_detail_unavailable[LVMPS_INITIAL_CATALOG_MAX] = {
    "reserved or unavailable initial material in plan: kplug.meta_loader",
    "reserved or unavailable initial material in plan: kplug.kernel_auth",
    "reserved or unavailable initial material in plan: kplug.type_system",
    "reserved or unavailable initial material in plan: kplug.decider_cic",
    "reserved or unavailable initial material in plan: kplug.base_checkers",
    "reserved or unavailable initial material in plan: kplug.base_types",
    "reserved or unavailable initial material in plan: kplug.constraint",
    "reserved or unavailable initial material in plan: kplug.boot_update"
};

static const char *const k_detail_order[LVMPS_INITIAL_CATALOG_MAX] = {
    "dependency order violation for initial material: kplug.meta_loader",
    "dependency order violation for initial material: kplug.kernel_auth",
    "dependency order violation for initial material: kplug.type_system",
    "dependency order violation for initial material: kplug.decider_cic",
    "dependency order violation for initial material: kplug.base_checkers",
    "dependency order violation for initial material: kplug.base_types",
    "dependency order violation for initial material: kplug.constraint",
    "dependency order violation for initial material: kplug.boot_update"
};

static const char *const k_detail_artifact[LVMPS_INITIAL_CATALOG_MAX] = {
    "empty artifact name for initial material: kplug.meta_loader",
    "empty artifact name for initial material: kplug.kernel_auth",
    "empty artifact name for initial material: kplug.type_system",
    "empty artifact name for initial material: kplug.decider_cic",
    "empty artifact name for initial material: kplug.base_checkers",
    "empty artifact name for initial material: kplug.base_types",
    "empty artifact name for initial material: kplug.constraint",
    "empty artifact name for initial material: kplug.boot_update"
};

static const char *const k_detail_path[LVMPS_INITIAL_CATALOG_MAX] = {
    "empty artifact path for initial material: kplug.meta_loader",
    "empty artifact path for initial material: kplug.kernel_auth",
    "empty artifact path for initial material: kplug.type_system",
    "empty artifact path for initial material: kplug.decider_cic",
    "empty artifact path for initial material: kplug.base_checkers",
    "empty artifact path for initial material: kplug.base_types",
    "empty artifact path for initial material: kplug.constraint",
    "empty artifact path for initial material: kplug.boot_update"
};

static const char *const k_detail_not_in_image[LVMPS_INITIAL_CATALOG_MAX] = {
    "artifact not listed in ProgramImage for initial material: kplug.meta_loader",
    "artifact not listed in ProgramImage for initial material: kplug.kernel_auth",
    "artifact not listed in ProgramImage for initial material: kplug.type_system",
    "artifact not listed in ProgramImage for initial material: kplug.decider_cic",
    "artifact not listed in ProgramImage for initial material: kplug.base_checkers",
    "artifact not listed in ProgramImage for initial material: kplug.base_types",
    "artifact not listed in ProgramImage for initial material: kplug.constraint",
    "artifact not listed in ProgramImage for initial material: kplug.boot_update"
};

size_t lvmps_initial_internal_index(const lv_initial_material_desc *desc)
{
    size_t i;

    for (i = 0u; i < (size_t)LVMPS_INITIAL_CATALOG_MAX; ++i) {
        if (&k_catalog[i] == desc) {
            return i;
        }
    }
    return (size_t)LVMPS_INITIAL_CATALOG_MAX;
}

/* ------------------------------------------------------------------- API */

lv_err lvmps_initial_catalog(const lv_initial_material_desc **out_entries,
                             uint32_t *out_count)
{
    if (out_entries != NULL) {
        *out_entries = NULL;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (out_entries == NULL || out_count == NULL) {
        return LV_E_INTERNAL;
    }
    *out_entries = k_catalog;
    *out_count = (uint32_t)LVMPS_INITIAL_CATALOG_MAX;
    return LV_OK;
}

/* True iff artifact is exactly one of the selected image's artifact names. */
static bool artifact_in_image(const lv_program_image *image,
                              const char *artifact, bool *out_bad_image)
{
    uint32_t i;

    *out_bad_image = false;
    if (image->artifact_count == 0u) {
        return false;
    }
    if (image->artifacts == NULL) {
        *out_bad_image = true;
        return false;
    }
    for (i = 0u; i < image->artifact_count; ++i) {
        const char *name = image->artifacts[i].name;

        if (name == NULL) {
            *out_bad_image = true;
            return false;
        }
        if (strcmp(name, artifact) == 0) {
            return true;
        }
    }
    return false;
}

lv_err lvmps_initial_plan_validate(const lv_initial_plan *plan,
                                   const lv_program_image *image,
                                   lv_diag *out_diag)
{
    bool seen[LVMPS_INITIAL_CATALOG_MAX];
    uint32_t i;
    size_t j;

    if (out_diag != NULL) {
        lvmps_diag_clear(out_diag);
    }
    if (plan == NULL || plan->struct_size < (uint32_t)sizeof(lv_initial_plan) ||
        plan->flags != 0u || plan->reserved != 0u ||
        (plan->entry_count > 0u && plan->entries == NULL)) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "invalid initial plan argument (null, struct_size, flags, reserved or entries)");
    }
    if (image != NULL && image->artifact_count > 0u &&
        image->artifacts == NULL) {
        return lvmps_initial_internal_fail(
            out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
            "image artifact list is missing");
    }

    memset(seen, 0, sizeof(seen));
    for (i = 0u; i < plan->entry_count; ++i) {
        const lv_initial_material_entry *entry = &plan->entries[i];
        const lv_initial_material_desc *desc;
        size_t idx;
        uint32_t d;

        if (entry->flags != 0u) {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                "initial plan entry flags must be 0");
        }
        desc = lvmps_initial_internal_desc(entry->id);
        if (desc == NULL) {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                "unknown initial material id in plan");
        }
        idx = lvmps_initial_internal_index(desc);
        if (seen[idx]) {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                k_detail_duplicate[idx]);
        }
        if (!desc->available || desc->plugin_id == NULL) {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                k_detail_unavailable[idx]);
        }
        if (entry->artifact == NULL || entry->artifact[0] == '\0') {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                k_detail_artifact[idx]);
        }
        if (entry->path == NULL || entry->path[0] == '\0') {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                k_detail_path[idx]);
        }
        for (d = 0u; d < desc->dependency_count; ++d) {
            uint32_t dep_id = desc->depends_on[d];
            const lv_initial_material_desc *dep_desc =
                lvmps_initial_internal_desc(dep_id);
            size_t dep_idx;

            if (dep_desc == NULL) {
                return lvmps_initial_internal_fail(
                    out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                    "catalogue dependency refers to an unknown material");
            }
            dep_idx = lvmps_initial_internal_index(dep_desc);
            if (!seen[dep_idx]) {
                return lvmps_initial_internal_fail(
                    out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                    k_detail_order[idx]);
            }
        }
        if (image != NULL) {
            bool bad_image = false;
            bool present = artifact_in_image(image, entry->artifact,
                                             &bad_image);

            if (bad_image) {
                return lvmps_initial_internal_fail(
                    out_diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                    "image artifact name is missing");
            }
            if (!present) {
                return lvmps_initial_internal_fail(
                    out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                    k_detail_not_in_image[idx]);
            }
        }
        seen[idx] = true;
    }

    /* Every required M1 material must appear exactly once. Duplicates were
     * rejected above, so a missing required entry is the only remaining
     * completeness failure. */
    for (j = 0u; j < (size_t)LVMPS_INITIAL_CATALOG_MAX; ++j) {
        if (k_catalog[j].required && !seen[j]) {
            return lvmps_initial_internal_fail(
                out_diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                k_detail_missing[j]);
        }
    }
    return LV_OK;
}

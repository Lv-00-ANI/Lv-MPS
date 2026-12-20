/* lv-MPS v1.11: declared kernel plugin manifest (M10 C6 / WP-07).
 *
 * Implements lvmps_kernel_plugin_manifest (kernel/initial.h). The manifest is
 * the complete static declaration of the kernel C plugin set from P-013 D1 /
 * T5 section 3.0 in canonical id order (lv_initial_material_id 1..25).
 *
 * Flags follow the frozen C6 ruling (D-9):
 *   - seven M1 initial root materials and kplug.boot_update: REQUIRED|AVAILABLE
 *   - protocol_system, lifecycle, slots_handover, deps, control and the nine
 *     wrapped kernel services effects/outbox/faults/store/recovery/artifact/
 *     diag/bridge/bridge_python: REQUIRED|AVAILABLE
 *   - resource: AVAILABLE only (wrapper exists via WP-10; not REQUIRED in the
 *     frozen C6 manifest)
 *   - scheduler: declared only (no wrapper yet, no REQUIRED)
 *   - verify_hooks: OPTIONAL only (verification/test deployments)
 *
 * The manifest only declares and names identities, versions, artifacts, ops
 * symbols and declarative dependency order. It adds no fixed point, grants no
 * loading privilege and never loads anything. Every entry is static data.
 */
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/ownership.h>
#include <lvmps/kernel/process.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/update.h>

#include "internal/initial/initial_manifest_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define M10_MANIFEST_COUNT 25u

#define M10_FLAG_REQ_AVAIL \
    ((uint32_t)(LV_KPLUG_MANIFEST_FLAG_REQUIRED | LV_KPLUG_MANIFEST_FLAG_AVAILABLE))

/* ------------------------------------------------- declarative dependencies */
/* Only catalogue ids are used; every id is earlier than the dependent entry
 * in canonical order (the required order for a manifest-driven load). The
 * initial-root edges match the frozen M1 catalogue exactly. */

/* Arrays are named after their CONSUMER (or as a shared common set), never
 * after one of the ids they list, so a dependency array cannot be mistaken
 * for the depends_on of the entry whose id it contains. kplug.meta_loader
 * has no dependencies (NULL/0); kplug.lifecycle depends on kernel_auth,
 * type_system and constraint (never on itself). */
static const uint32_t k_deps_kernel_auth[] = {LV_INIT_META_LOADER};
static const uint32_t k_deps_type_system[] = {LV_INIT_KERNEL_AUTH};
static const uint32_t k_deps_decider_cic[] = {LV_INIT_TYPE_SYSTEM};
static const uint32_t k_deps_base_checkers[] = {LV_INIT_DECIDER_CIC};
static const uint32_t k_deps_base_types[] = {LV_INIT_BASE_CHECKERS};
static const uint32_t k_deps_constraint[] = {LV_INIT_BASE_TYPES,
                                             LV_INIT_KERNEL_AUTH};
static const uint32_t k_deps_boot_update[] = {LV_INIT_KERNEL_AUTH,
                                              LV_INIT_TYPE_SYSTEM,
                                              LV_INIT_CONSTRAINT};
static const uint32_t k_deps_auth_type[] = {LV_INIT_KERNEL_AUTH,
                                            LV_INIT_TYPE_SYSTEM};
static const uint32_t k_deps_auth_type_constraint[] = {
    LV_INIT_KERNEL_AUTH, LV_INIT_TYPE_SYSTEM, LV_INIT_CONSTRAINT};
static const uint32_t k_deps_slots_handover[] = {LV_INIT_KERNEL_AUTH,
                                                 LV_INIT_TYPE_SYSTEM,
                                                 LV_INIT_LIFECYCLE};
static const uint32_t k_deps_deps[] = {LV_INIT_KERNEL_AUTH,
                                       LV_INIT_TYPE_SYSTEM,
                                       LV_INIT_LIFECYCLE};
static const uint32_t k_deps_control[] = {LV_INIT_KERNEL_AUTH,
                                          LV_INIT_TYPE_SYSTEM,
                                          LV_INIT_LIFECYCLE};
static const uint32_t k_deps_outbox[] = {LV_INIT_KERNEL_AUTH,
                                         LV_INIT_TYPE_SYSTEM,
                                         LV_INIT_EFFECTS};
static const uint32_t k_deps_recovery[] = {LV_INIT_KERNEL_AUTH,
                                           LV_INIT_TYPE_SYSTEM,
                                           LV_INIT_EFFECTS, LV_INIT_OUTBOX,
                                           LV_INIT_STORE};
static const uint32_t k_deps_artifact[] = {LV_INIT_KERNEL_AUTH,
                                           LV_INIT_TYPE_SYSTEM, LV_INIT_STORE};
static const uint32_t k_deps_bridge_python[] = {LV_INIT_KERNEL_AUTH,
                                                LV_INIT_TYPE_SYSTEM,
                                                LV_INIT_BRIDGE};
static const uint32_t k_deps_resource[] = {LV_INIT_KERNEL_AUTH,
                                           LV_INIT_TYPE_SYSTEM,
                                           LV_INIT_CONSTRAINT, LV_INIT_STORE};
static const uint32_t k_deps_scheduler[] = {LV_INIT_KERNEL_AUTH,
                                            LV_INIT_TYPE_SYSTEM,
                                            LV_INIT_RESOURCE};

/* ------------------------------------------------------------- manifest */
/* Plugin id hashes are FNV-1a 64 of the plugin_id string (lvmps_fnv1a64);
 * expected_version is the exact loader version (all wrappers are version 1). */

static const lv_kernel_plugin_manifest_entry k_manifest[M10_MANIFEST_COUNT] = {
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_META_LOADER,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.meta_loader",
        .plugin_id_hash = UINT64_C(0x1b9fd8e2a61451fd),
        .expected_version = 1u,
        .artifact_name = "kplug_meta_loader.so",
        .ops_symbol = LVMPS_META_LOADER_OPS_SYMBOL,
        .depends_on = NULL,
        .dependency_count = 0u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_KERNEL_AUTH,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.kernel_auth",
        .plugin_id_hash = UINT64_C(0xf04b5d7ad3765230),
        .expected_version = 1u,
        .artifact_name = "kplug_kernel_auth.so",
        .ops_symbol = LVMPS_KERNEL_AUTH_OPS_SYMBOL,
        .depends_on = k_deps_kernel_auth,
        .dependency_count = 1u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_TYPE_SYSTEM,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.type_system",
        .plugin_id_hash = UINT64_C(0x972a2cfc1c54e1a0),
        .expected_version = 1u,
        .artifact_name = "kplug_type_system.so",
        .ops_symbol = LVMPS_TYPE_SYSTEM_OPS_SYMBOL,
        .depends_on = k_deps_type_system,
        .dependency_count = 1u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_DECIDER_CIC,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.decider_cic",
        .plugin_id_hash = UINT64_C(0x8494e549f1a772ac),
        .expected_version = 1u,
        .artifact_name = "kplug_decider_cic.so",
        .ops_symbol = LVMPS_DECIDER_CIC_SYMBOL,
        .depends_on = k_deps_decider_cic,
        .dependency_count = 1u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_BASE_CHECKERS,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.base_checkers",
        .plugin_id_hash = UINT64_C(0xb6fc18b2397cf762),
        .expected_version = 1u,
        .artifact_name = "kplug_base_checkers.so",
        .ops_symbol = LVMPS_BASE_CHECKERS_OPS_SYMBOL,
        .depends_on = k_deps_base_checkers,
        .dependency_count = 1u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_BASE_TYPES,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.base_types",
        .plugin_id_hash = UINT64_C(0xeb3024a1cfa0fb43),
        .expected_version = 1u,
        .artifact_name = "kplug_base_types.so",
        .ops_symbol = LVMPS_BASE_TYPES_OPS_SYMBOL,
        .depends_on = k_deps_base_types,
        .dependency_count = 1u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_CONSTRAINT,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_INITIAL_ROOT,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.constraint",
        .plugin_id_hash = UINT64_C(0x4ccdf96f26799ceb),
        .expected_version = 1u,
        .artifact_name = "kplug_constraint.so",
        .ops_symbol = LVMPS_CONSTRAINT_OPS_SYMBOL,
        .depends_on = k_deps_constraint,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_BOOT_UPDATE,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_BOOT_UPDATE,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.boot_update",
        .plugin_id_hash = UINT64_C(0xf51a7e6b47903168),
        .expected_version = 1u,
        .artifact_name = "kplug_boot_update.so",
        .ops_symbol = LVMPS_UPDATE_OPS_SYMBOL,
        .depends_on = k_deps_boot_update,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_PROTOCOL_SYSTEM,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.protocol_system",
        .plugin_id_hash = UINT64_C(0xc60155dc4e9300dc),
        .expected_version = 1u,
        .artifact_name = "kplug_protocol_system.so",
        .ops_symbol = LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_LIFECYCLE,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.lifecycle",
        .plugin_id_hash = UINT64_C(0x8374db0acf433358),
        .expected_version = 1u,
        .artifact_name = "kplug_lifecycle.so",
        .ops_symbol = LVMPS_LIFECYCLE_OPS_SYMBOL,
        .depends_on = k_deps_auth_type_constraint,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_SLOTS_HANDOVER,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.slots_handover",
        .plugin_id_hash = UINT64_C(0xabb7924f91a856bd),
        .expected_version = 1u,
        .artifact_name = "kplug_slots_handover.so",
        .ops_symbol = LVMPS_SLOTS_OPS_SYMBOL,
        .depends_on = k_deps_slots_handover,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_DEPS,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.deps",
        .plugin_id_hash = UINT64_C(0xa43ea01140b43192),
        .expected_version = 1u,
        .artifact_name = "kplug_deps.so",
        .ops_symbol = LVMPS_DEPS_OPS_SYMBOL,
        .depends_on = k_deps_deps,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_CONTROL,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.control",
        .plugin_id_hash = UINT64_C(0x9f8009b32683fc31),
        .expected_version = 1u,
        .artifact_name = "kplug_control.so",
        .ops_symbol = LVMPS_CONTROL_OPS_SYMBOL,
        .depends_on = k_deps_control,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_EFFECTS,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.effects",
        .plugin_id_hash = UINT64_C(0xc338ce8380cc71d2),
        .expected_version = 1u,
        .artifact_name = "kplug_effects.so",
        .ops_symbol = LVMPS_EFFECT_OPS_SYMBOL,
        .depends_on = k_deps_auth_type_constraint,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_OUTBOX,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.outbox",
        .plugin_id_hash = UINT64_C(0xad33a15bf42c50d9),
        .expected_version = 1u,
        .artifact_name = "kplug_outbox.so",
        .ops_symbol = LVMPS_OUTBOX_OPS_SYMBOL,
        .depends_on = k_deps_outbox,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_FAULTS,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.faults",
        .plugin_id_hash = UINT64_C(0x6b5c86922f01aa81),
        .expected_version = 1u,
        .artifact_name = "kplug_faults.so",
        .ops_symbol = LVMPS_FAULTS_OPS_SYMBOL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_STORE,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.store",
        .plugin_id_hash = UINT64_C(0x32b3e8441cce81dd),
        .expected_version = 1u,
        .artifact_name = "kplug_store.so",
        .ops_symbol = LVMPS_STORE_OPS_SYMBOL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_RECOVERY,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.recovery",
        .plugin_id_hash = UINT64_C(0xd897d09f27e1e1e3),
        .expected_version = 1u,
        .artifact_name = "kplug_recovery.so",
        .ops_symbol = LVMPS_RECOVERY_OPS_SYMBOL,
        .depends_on = k_deps_recovery,
        .dependency_count = 5u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_ARTIFACT,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.artifact",
        .plugin_id_hash = UINT64_C(0xfcb1faa0ba88b9a6),
        .expected_version = 1u,
        .artifact_name = "kplug_artifact.so",
        .ops_symbol = LVMPS_ARTIFACT_OPS_SYMBOL,
        .depends_on = k_deps_artifact,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_DIAG,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.diag",
        .plugin_id_hash = UINT64_C(0x3b39a01104ea7293),
        .expected_version = 1u,
        .artifact_name = "kplug_diag.so",
        .ops_symbol = NULL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_BRIDGE,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.bridge",
        .plugin_id_hash = UINT64_C(0xdd4d9a90e83e9bc9),
        .expected_version = 1u,
        .artifact_name = "kplug_bridge.so",
        .ops_symbol = LVMPS_BRIDGE_SYMBOL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_BRIDGE_PYTHON,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = M10_FLAG_REQ_AVAIL,
        .plugin_id = "kplug.bridge_python",
        .plugin_id_hash = UINT64_C(0x3841807d8ba1ef84),
        .expected_version = 1u,
        .artifact_name = "kplug_bridge_python.so",
        .ops_symbol = LVMPS_BRIDGE_SYMBOL,
        .depends_on = k_deps_bridge_python,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_RESOURCE,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = (uint32_t)LV_KPLUG_MANIFEST_FLAG_AVAILABLE,
        .plugin_id = "kplug.resource",
        .plugin_id_hash = UINT64_C(0x1ea651551f59ba70),
        .expected_version = 1u,
        .artifact_name = "kplug_resource.so",
        .ops_symbol = LVMPS_OWNERSHIP_OPS_SYMBOL,
        .depends_on = k_deps_resource,
        .dependency_count = 4u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_SCHEDULER,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_KERNEL_PLUGIN,
        .flags = (uint32_t)LV_KPLUG_MANIFEST_FLAG_NONE,
        .plugin_id = "kplug.scheduler",
        .plugin_id_hash = UINT64_C(0xeeddcb1cd325a199),
        .expected_version = 1u,
        .artifact_name = "kplug_scheduler.so",
        .ops_symbol = NULL,
        .depends_on = k_deps_scheduler,
        .dependency_count = 3u
    },
    {
        .struct_size = (uint32_t)sizeof(lv_kernel_plugin_manifest_entry),
        .id = (uint32_t)LV_INIT_VERIFY_HOOKS,
        .plugin_class = (uint32_t)LV_KPLUG_CLASS_OPTIONAL_VERIFY,
        .flags = (uint32_t)LV_KPLUG_MANIFEST_FLAG_OPTIONAL,
        .plugin_id = "kplug.verify_hooks",
        .plugin_id_hash = UINT64_C(0xd9662003449b35b2),
        .expected_version = 1u,
        .artifact_name = "kplug_verify_hooks.so",
        .ops_symbol = NULL,
        .depends_on = k_deps_auth_type,
        .dependency_count = 2u
    }
};


/* Fail-closed dependency/order validation of the declared manifest. The
 * static table below is valid; this guard prevents a future edit from
 * silently introducing a self-dependency, a future-id dependency, an unknown
 * id, a repeated dependency or non-canonical entry order. */
lv_err lvmps_initial_manifest_validate_dependencies(
    const lv_kernel_plugin_manifest_entry *entries, uint32_t count)
{
    uint32_t i;
    uint32_t j;
    uint32_t k;

    if (entries == NULL || count == 0u ||
        count > LVMPS_KPLUG_MANIFEST_MAX) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < count; ++i) {
        const lv_kernel_plugin_manifest_entry *entry = &entries[i];

        if (entry->id == 0u ||
            entry->dependency_count > LVMPS_KPLUG_MANIFEST_MAX ||
            (entry->dependency_count > 0u && entry->depends_on == NULL)) {
            return LV_E_INTERNAL;
        }
        if (i > 0u && entry->id <= entries[i - 1u].id) {
            return LV_E_INTERNAL;
        }
        for (j = 0u; j < entry->dependency_count; ++j) {
            uint32_t dep = entry->depends_on[j];
            bool found_earlier = false;

            /* dep >= entry->id covers self-dependencies (dep == id) and
             * future ids (dep > id) in one fail-closed check. */
            if (dep == 0u || dep >= entry->id) {
                return LV_E_INTERNAL;
            }
            for (k = 0u; k < j; ++k) {
                if (entry->depends_on[k] == dep) {
                    return LV_E_INTERNAL;
                }
            }
            for (k = 0u; k < i; ++k) {
                if (entries[k].id == dep) {
                    found_earlier = true;
                    break;
                }
            }
            if (!found_earlier) {
                return LV_E_INTERNAL;
            }
        }
    }
    return LV_OK;
}

lv_err lvmps_kernel_plugin_manifest(
    const lv_kernel_plugin_manifest_entry **out_entries, uint32_t *out_count)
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
    if (lvmps_initial_manifest_validate_dependencies(k_manifest,
                                                     M10_MANIFEST_COUNT) !=
        LV_OK) {
        return LV_E_INTERNAL; /* malformed declared manifest fails closed */
    }
    *out_entries = k_manifest;
    *out_count = M10_MANIFEST_COUNT;
    return LV_OK;
}

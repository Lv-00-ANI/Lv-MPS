/* M3 independent verification fixture (V lane, task-41).
 *
 * Creates the real public-ABI host objects (arena, handle table, CellCore,
 * fault log, judge, gate, kernel plugin loader, Stage-0 boot), builds a real
 * ProgramImage and initial-material plan from the public catalogue and loads
 * the real kplug_*.so initial materials from LVMPS_V111_KPLUG_DIR.
 *
 * Only public headers are included. No implementation-internal state is read;
 * observations use public return values, public records and externally visible
 * effects.
 */
#ifndef M3_FIXTURE_H
#define M3_FIXTURE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>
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

#include "m3_probe_common.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M3_FX_MAX_INITIAL 8
#define M3_FX_ARENA_BYTES (16u * 1024u * 1024u)
#define M3_FX_PATH_MAX 512u
#define M3_FX_PLAN_PATH_MAX 1024u
#define M3_FX_NAME_MAX 64u
#define M3_FX_ISSUANCE_DOMAIN 0x4D315631ull /* "M3V1" */
#define M3_FX_REALM 0x4D315200ull
#define M3_FX_COMMIT "m3v-probe-image-commit-0001"

typedef struct m3_fixture {
    void *arena_mem;
    size_t arena_bytes;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    lv_plugin_loader *loader;
    lv_boot *boot;
    lv_mechanism_table mech;
    lv_program_image image;
    lv_initial_services services;
    lv_initial_plan plan;
    lv_initial_material_entry plan_entries[M3_FX_MAX_INITIAL];
    lv_plugin_load_record initial_records[M3_FX_MAX_INITIAL];
    uint32_t initial_count;
    char plugin_dir[M3_FX_PATH_MAX];
    char plan_artifacts[M3_FX_MAX_INITIAL][M3_FX_NAME_MAX];
    char plan_paths[M3_FX_MAX_INITIAL][M3_FX_PLAN_PATH_MAX];
    char image_artifact_names[M3_FX_MAX_INITIAL][M3_FX_NAME_MAX];
    lv_artifact image_artifacts[M3_FX_MAX_INITIAL];
    uint64_t boot_generation;
    uint32_t catalog_count;
    uint32_t plan_count;
} m3_fixture;

/* Resolve the kplug directory: LVMPS_V111_KPLUG_DIR, then LVMPS_M3_PLUGIN_DIR,
 * then build/linux/v111/kplug relative to the current directory. */
const char *m3_plugin_dir(void);

/* Prepare objects and the canonical plan/image for a kplug directory. Does not
 * create the boot object. Returns LV_OK or the first error; on error the
 * fixture is left partially initialised and must not be used further. */
lv_err m3_fx_prepare(m3_fixture *fx, const char *plugin_dir, lv_diag *diag);

/* Create the Stage-0 boot object. */
lv_err m3_fx_boot_create(m3_fixture *fx, lv_diag *diag);

/* select + verify_image (STAGING, A0). */
lv_err m3_fx_select_verify(m3_fixture *fx, lv_diag *diag);

/* Load the canonical initial group (requires STAGING). */
lv_err m3_fx_load_group(m3_fixture *fx, lv_diag *diag);

/* Commit the boot attempt (requires STAGING with loaded materials). */
lv_err m3_fx_commit(m3_fixture *fx, lv_diag *diag);

/* Full happy path: prepare + boot_create + select_verify + load_group + commit. */
lv_err m3_fx_start(m3_fixture *fx, const char *plugin_dir, lv_diag *diag);

/* Create a restricted task Cell (child of parent, or root when parent is zero),
 * drive it CREATED->LOADING->READY->RUNNING and return its id. */
lv_err m3_fx_make_task(m3_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                       uint32_t max_inflight, lv_cell_id *out_task,
                       lv_diag *diag);

/* Issue a target capability owned by 'owner' with the given type tag. */
lv_err m3_fx_issue_target(m3_fixture *fx, lv_cell_id owner, uint32_t type_tag,
                          uint32_t mode, lv_handle *out, lv_diag *diag);

/* Fill a gate request with a fresh op id and a future deadline. */
lv_err m3_fx_request(m3_fixture *fx, lv_cell_id actor, lv_handle target,
                     uint32_t target_type, uint32_t effect_kind,
                     uint32_t reserved_units, lv_gate_request *out,
                     lv_diag *diag);

/* Bind a restricted task end-to-end: compile+install allow view, bind kernel
 * default authorization, install the gate version tuple. The allow view is
 * compiled from entries[0..n-1]. Returns the installed binding and auth record. */
lv_err m3_fx_bind_task(m3_fixture *fx, lv_cell_id task,
                       const lv_allow_entry *entries, uint32_t entry_count,
                       uint64_t type_version, uint64_t policy_version,
                       lv_allow_binding *out_binding,
                       lv_auth_binding_record *out_auth, lv_diag *diag);

/* Convenience: build a single ALLOW entry. */
lv_allow_entry m3_allow(uint32_t effect_kind, uint32_t target_type,
                        uint64_t max_units);
lv_allow_entry m3_deny(uint32_t effect_kind, uint32_t target_type,
                       uint64_t max_units);

/* Copy the kplug directory into a fresh /var/tmp directory (for failure
 * injection: caller mutates the copy, never build artifacts). */
int m3_fx_copy_plugin_dir(const char *src, char *dst, size_t dst_cap);

#ifdef __cplusplus
}
#endif

#endif /* M3_FIXTURE_H */
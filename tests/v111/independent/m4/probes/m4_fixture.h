/* M4 independent verification fixture (V lane, task-45).
 *
 * Creates the real public-ABI host objects (arena, handle table, CellCore,
 * fault log, judge, gate, kernel plugin loader, Stage-0 boot), builds a real
 * ProgramImage and initial-material plan from the public catalogue, loads the
 * real kplug_*.so initial materials from LVMPS_V111_KPLUG_DIR and resolves the
 * M4 optional kernel_auth model/mode ops from kplug.kernel_auth via the public
 * loader resolve API.
 *
 * Only public headers are included. No implementation-internal state is read;
 * observations use public return values, public records and externally visible
 * effects.
 */
#ifndef M4_FIXTURE_H
#define M4_FIXTURE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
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
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/type.h>

#include "m4_probe_common.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M4_FX_MAX_INITIAL 8
#define M4_FX_ARENA_BYTES (16u * 1024u * 1024u)
#define M4_FX_PATH_MAX 512u
#define M4_FX_PLAN_PATH_MAX 1024u
#define M4_FX_NAME_MAX 64u
#define M4_FX_ISSUANCE_DOMAIN UINT64_C(0x4D345631) /* "M4V1" */
#define M4_FX_REALM UINT64_C(0x4D345200)
#define M4_FX_COMMIT "m4v-probe-image-commit-0001"
#define M4_FX_KPLUG_AUTH_ID "kplug.kernel_auth"
#define M4_FX_KPLUG_AUTH_ID_HASH UINT64_C(0xf04b5d7ad3765230)

typedef struct m4_fixture {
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
    lv_initial_material_entry plan_entries[M4_FX_MAX_INITIAL];
    lv_plugin_load_record initial_records[M4_FX_MAX_INITIAL];
    uint32_t initial_count;
    char plugin_dir[M4_FX_PATH_MAX];
    char plan_artifacts[M4_FX_MAX_INITIAL][M4_FX_NAME_MAX];
    char plan_paths[M4_FX_MAX_INITIAL][M4_FX_PLAN_PATH_MAX];
    char image_artifact_names[M4_FX_MAX_INITIAL][M4_FX_NAME_MAX];
    lv_artifact image_artifacts[M4_FX_MAX_INITIAL];
    uint64_t boot_generation;
    uint32_t catalog_count;
    uint32_t plan_count;
    uint64_t auth_load_id;
    const lv_kernel_auth_model_ops *model;
    const lv_mode_service_ops *mode;
    const lv_kernel_auth_ops *auth_v1;
    int resolved;
} m4_fixture;

const char *m4_plugin_dir(void);

/* Set before m4_fx_start: create the gate with LV_GATE_FLAG_STRICT_HOT. */
void m4_fx_set_strict_hot(int on);
/* Copy only the kplug .so files into a fresh /var/tmp directory. */
int m4_fx_copy_plugin_dir(const char *src, char *dst, size_t dst_cap);

lv_err m4_fx_prepare(m4_fixture *fx, const char *plugin_dir, lv_diag *diag);
lv_err m4_fx_boot_create(m4_fixture *fx, lv_diag *diag);
lv_err m4_fx_select_verify(m4_fixture *fx, lv_diag *diag);
lv_err m4_fx_load_group(m4_fixture *fx, lv_diag *diag);
lv_err m4_fx_commit(m4_fixture *fx, lv_diag *diag);
/* Full happy path: prepare + boot_create + select_verify + load_group + commit
 * + resolve M4 model/mode ops. */
lv_err m4_fx_start(m4_fixture *fx, const char *plugin_dir, lv_diag *diag);
/* Resolve lvmps_kernel_auth_model_ops_v1 / lvmps_mode_ops_v1 via loader resolve. */
lv_err m4_fx_resolve_ops(m4_fixture *fx, lv_diag *diag);

/* Create a restricted root Cell (parent zero) in RUNNING. */
lv_err m4_fx_make_root(m4_fixture *fx, uint64_t quota_units,
                       uint32_t max_inflight, lv_cell_id *out, lv_diag *diag);
/* Create a restricted Cell (parent may zero), drive to RUNNING. */
lv_err m4_fx_make_cell(m4_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                       uint32_t max_inflight, lv_cell_id *out, lv_diag *diag);
/* Create an unrestricted Cell through mode_ops->cell_add (grant validated). */
lv_err m4_fx_make_unrestricted(m4_fixture *fx, lv_cell_id parent,
                               uint64_t quota_units, uint32_t max_inflight,
                               const lv_binding_key *grant_key,
                               uint64_t grant_generation, lv_cell_id *out,
                               lv_diag *diag);
/* Drive a freshly created Cell CREATED->LOADING->READY->RUNNING. */
lv_err m4_fx_activate_cell(m4_fixture *fx, lv_cell_id id, lv_diag *diag);
/* Issue a target capability owned by owner with type tag and mode. */
lv_err m4_fx_issue_target(m4_fixture *fx, lv_cell_id owner, uint32_t type_tag,
                          uint32_t mode, lv_handle *out, lv_diag *diag);
/* Fill a gate request with a fresh op id and future deadline. */
lv_err m4_fx_request(m4_fixture *fx, lv_cell_id actor, lv_handle target,
                     uint32_t target_type, uint32_t mode, uint32_t effect_kind,
                     uint32_t reserved_units, lv_gate_request *out,
                     lv_diag *diag);
lv_err m4_fx_set_versions(m4_fixture *fx, lv_cell_id cell,
                          const lv_gate_versions *versions, lv_diag *diag);
lv_err m4_fx_now(m4_fixture *fx, lv_mono_time *out);

#ifdef __cplusplus
}
#endif

#endif /* M4_FIXTURE_H */

/* M10 WP-11/12 independent public-ABI fixture.
 * Only public lvmps headers; no implementation internals. Mirrors the
 * documented host assembly (arena/CellCore/fault log/judge/gate/loader/Stage-0
 * boot + initial material group) and opens protocol_system, lifecycle, deps and
 * the effect service through public ops symbols. */
#ifndef M10_FX_H
#define M10_FX_H
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/protocol.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/lifecycle.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/protocol.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>
#include "wp10_probe_common.h"
#ifdef __cplusplus
extern "C" {
#endif
#define M10_FX_MAX_INITIAL 8
#define M10_FX_ARENA_BYTES (64u * 1024u * 1024u)
#define M10_FX_PATH_MAX 512u
#define M10_FX_PLAN_PATH_MAX 1024u
#define M10_FX_NAME_MAX 64u
#define M10_FX_ISSUANCE_DOMAIN UINT64_C(0x4D313056) /* M10V */
#define M10_FX_REALM UINT64_C(0x4D313052) /* M10R */
#define M10_FX_COMMIT "m10-wp1112-probe-image-0001"
typedef struct m10_fx {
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
    lv_initial_material_entry plan_entries[M10_FX_MAX_INITIAL];
    lv_plugin_load_record initial_records[M10_FX_MAX_INITIAL];
    uint32_t initial_count;
    char plugin_dir[M10_FX_PATH_MAX];
    char plan_artifacts[M10_FX_MAX_INITIAL][M10_FX_NAME_MAX];
    char plan_paths[M10_FX_MAX_INITIAL][M10_FX_PLAN_PATH_MAX];
    char image_artifact_names[M10_FX_MAX_INITIAL][M10_FX_NAME_MAX];
    lv_artifact image_artifacts[M10_FX_MAX_INITIAL];
    uint64_t boot_generation;
    uint32_t plan_count;
    /* loaded kernel services */
    const lv_protocol_system_ops *proto;
    const lv_lifecycle_ops *life;
    const lv_deps_ops *deps;
    uint64_t load_proto;
    uint64_t load_life;
    void *deps_dl;
    void *deps_instance;
    const lv_kernel_plugin_desc *deps_desc;
    /* effect service (library ops symbols) */
    lv_faults *fault_svc;
    lv_effects *effects;
    const lv_effect_ops *eo;
    lv_mono_time now;
    int services_ready;
    int effects_ready;
} m10_fx;
const char *m10_plugin_dir(void);
lv_err m10_fx_start(m10_fx *fx, const char *plugin_dir, lv_diag *diag);
lv_err m10_fx_services(m10_fx *fx, lv_diag *diag);
lv_err m10_fx_effects_open(m10_fx *fx, lv_diag *diag);
lv_err m10_cell(m10_fx *fx, lv_cell_id parent, uint32_t roles,
                uint32_t max_inflight, uint64_t quota_units, lv_cell_id *out);
lv_err m10_task(m10_fx *fx, lv_cell_id parent, const char *subject,
                lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag);
lv_err m10_task_roles(m10_fx *fx, lv_cell_id parent, const char *subject,
                      uint32_t roles, lv_cell_id *out_cell, lv_task_info *out_info,
                      lv_diag *diag);
lv_err m10_task_legacy(m10_fx *fx, lv_cell_id parent, const char *subject,
                       lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag);
lv_err m10_task_bad_size(m10_fx *fx, lv_cell_id parent, const char *subject,
                         uint32_t bad_size, lv_cell_id *out_cell,
                         lv_task_info *out_info, lv_diag *diag);
lv_err m10_bind(m10_fx *fx, lv_cell_id cell, const lv_allow_entry *entries,
                uint32_t entry_count, uint64_t type_version,
                uint64_t policy_version, lv_allow_binding *out_binding,
                lv_auth_binding_record *out_auth, lv_diag *diag);
lv_allow_entry m10_allow(uint32_t effect_kind, uint32_t target_type,
                         uint64_t max_units);
lv_err m10_issue(m10_fx *fx, lv_cell_id owner, uint32_t type_tag, lv_handle *out);
lv_err m10_gate_req(m10_fx *fx, lv_cell_id actor, lv_handle target,
                    uint32_t target_type, uint32_t effect_kind,
                    uint64_t units, lv_op_id op, lv_gate_request *out);
lv_err m10_gate_invoke(m10_fx *fx, lv_gate_request *req, int *out_called,
                       lv_finish_report *out_rep, lv_diag *diag);
#ifdef __cplusplus
}
#endif
#endif
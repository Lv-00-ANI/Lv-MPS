/* M6b independent verification fixture (V lane, task-50).
 *
 * Creates the real public-ABI host objects (arena, handle table, CellCore,
 * fault log, judge, gate, kernel plugin loader, Stage-0 boot), builds a real
 * ProgramImage and initial-material plan from the public catalogue, loads the
 * real kplug_*.so initial materials from LVMPS_V111_KPLUG_DIR and resolves the
 * M6b services exported by liblvmps_v111.a (store/artifact/recovery ops; git
 * write functions are public headers). Only public headers and documented
 * service entry symbols are used; no implementation-internal state is read.
 */
#ifndef M6B_FIXTURE_H
#define M6B_FIXTURE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/meta.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>

#include "m6b_probe_common.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M6B_FX_MAX_INITIAL 8
#define M6B_FX_ARENA_BYTES (16u * 1024u * 1024u)
#define M6B_FX_PATH_MAX 512u
#define M6B_FX_PLAN_PATH_MAX 1024u
#define M6B_FX_NAME_MAX 64u
#define M6B_FX_ISSUANCE_DOMAIN UINT64_C(0x4D36425631) /* "M6BV1" */
#define M6B_FX_REALM UINT64_C(0x4D364200)
#define M6B_FX_COMMIT "m6bv-probe-image-commit-0001"

typedef struct m6b_fixture {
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
    lv_initial_material_entry plan_entries[M6B_FX_MAX_INITIAL];
    lv_plugin_load_record initial_records[M6B_FX_MAX_INITIAL];
    uint32_t initial_count;
    char plugin_dir[M6B_FX_PATH_MAX];
    char plan_artifacts[M6B_FX_MAX_INITIAL][M6B_FX_NAME_MAX];
    char plan_paths[M6B_FX_MAX_INITIAL][M6B_FX_PLAN_PATH_MAX];
    char image_artifact_names[M6B_FX_MAX_INITIAL][M6B_FX_NAME_MAX];
    lv_artifact image_artifacts[M6B_FX_MAX_INITIAL];
    uint64_t boot_generation;
    uint32_t catalog_count;
    uint32_t plan_count;
} m6b_fixture;

/* Public documented M6b service entries exported by liblvmps_v111.a (D-11:
 * kplug wrappers belong to M3/M6c; the ops entries are the frozen header
 * symbols; artifact provider open/close instantiate the root-bound provider). */
const lv_store_ops *lvmps_store_ops_v1(void);
const lv_artifact_ops *lvmps_artifact_ops_v1(void);
const lv_recovery_ops *lvmps_recovery_ops_v1(void);
lv_err lvmps_artifact_provider_open(const char *root_path, uint32_t flags,
                                    lv_artifact_ops **out_ops, lv_diag *diag);
void lvmps_artifact_provider_close(lv_artifact_ops *ops);

/* Resolve the kplug directory: LVMPS_V111_KPLUG_DIR, then LVMPS_M6B_PLUGIN_DIR,
 * then build/linux/v111/kplug relative to the current directory. */
const char *m6b_plugin_dir(void);

lv_err m6b_fx_prepare(m6b_fixture *fx, const char *plugin_dir, lv_diag *diag);
lv_err m6b_fx_boot_create(m6b_fixture *fx, lv_diag *diag);
lv_err m6b_fx_select_verify(m6b_fixture *fx, lv_diag *diag);
lv_err m6b_fx_load_group(m6b_fixture *fx, lv_diag *diag);
lv_err m6b_fx_commit(m6b_fixture *fx, lv_diag *diag);
/* Full happy path: prepare + boot_create + select_verify + load_group + commit.
 * fx->services.type_system is then ready. */
lv_err m6b_fx_start(m6b_fixture *fx, const char *plugin_dir, lv_diag *diag);

/* Create a restricted Cell (parent may be zero) driven to RUNNING. */
lv_err m6b_fx_make_cell(m6b_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                        uint32_t max_inflight, lv_cell_id *out, lv_diag *diag);
lv_err m6b_fx_make_root(m6b_fixture *fx, uint64_t quota_units, uint32_t max_inflight,
                        lv_cell_id *out, lv_diag *diag);

/* Open the default store ops with root/flags/required durability. */
lv_err m6b_open_store(lv_store **out, const char *root, const char *backend_id,
                      uint32_t flags, uint32_t required_durability, lv_diag *diag);

/* Create a unique scratch directory under /var/tmp (mode 0700). Returns 0 on
 * success. The path is emitted in "out". */
int m6b_scratch_create(const char *tag, char *out, size_t cap);
/* Recursively remove a scratch directory created by m6b_scratch_create. */
void m6b_scratch_rm(const char *path);
int m6b_write_file(const char *path, const void *data, size_t len);
int m6b_read_file(const char *path, void *buf, size_t cap, size_t *out_len);
int m6b_file_size(const char *path, size_t *out_len);
/* Truncate / flip a byte in a file at offset; returns 0 on success. */
int m6b_file_truncate(const char *path, size_t keep);
int m6b_file_flip_byte(const char *path, size_t offset);
/* Locate a git repository directory at or below dir (a directory containing a
 * .git entry). Returns 0 and writes the repo path when found. */
int m6b_find_git_repo(const char *dir, char *out, size_t cap);

/* Find the first regular file under dir whose bytes contain needle (files
 * larger than 8 MiB are skipped). Returns 0 and writes path/size/needle offset. */
int m6b_find_file_content(const char *dir, const char *needle, char *out, size_t cap,
                          size_t *out_size, size_t *out_offset);

/* Find the first regular file under dir whose path contains "needle" and
 * whose size is the largest (or simply the first if needle == NULL); returns 0
 * when found. Intended for external observation of implementation file layout
 * (not internal state). */
int m6b_find_file(const char *dir, const char *needle, char *out, size_t cap,
                  size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif /* M6B_FIXTURE_H */

/* M6c P06 independent verification: public-ABI Stage-0 boot fixture used only
 * to obtain a real lv_type_system_ops (real kplug initial materials) for the
 * real recovery service. Adapted from the M6b independent verification fixture
 * (public headers only; no implementation-internal state). */
#ifndef M6CV_BOOTFX_H
#define M6CV_BOOTFX_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/type.h>

#define M6CV_FX_MAX_INITIAL 8
#define M6CV_FX_ARENA_BYTES (16u * 1024u * 1024u)
#define M6CV_FX_PATH_MAX 512u
#define M6CV_FX_PLAN_PATH_MAX 1024u
#define M6CV_FX_NAME_MAX 64u
#define M6CV_FX_ISSUANCE_DOMAIN UINT64_C(0x4D36435631)
#define M6CV_FX_REALM UINT64_C(0x4D364300)
#define M6CV_FX_COMMIT "m6cv-p06-probe-image-commit-0001"

typedef struct m6cv_bootfx {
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
    lv_initial_material_entry plan_entries[M6CV_FX_MAX_INITIAL];
    lv_plugin_load_record initial_records[M6CV_FX_MAX_INITIAL];
    uint32_t initial_count;
    char plugin_dir[M6CV_FX_PATH_MAX];
    char plan_artifacts[M6CV_FX_MAX_INITIAL][M6CV_FX_NAME_MAX];
    char plan_paths[M6CV_FX_MAX_INITIAL][M6CV_FX_PLAN_PATH_MAX];
    char image_artifact_names[M6CV_FX_MAX_INITIAL][M6CV_FX_NAME_MAX];
    lv_artifact image_artifacts[M6CV_FX_MAX_INITIAL];
} m6cv_bootfx;

lv_err m6cv_bootfx_start(m6cv_bootfx *fx, const char *plugin_dir, lv_diag *diag);
int m6cv_scratch_create(const char *tag, char *out, size_t cap);
void m6cv_scratch_rm(const char *path);
lv_err m6cv_open_store(lv_store **out, const char *root, uint32_t required_durability, lv_diag *diag);
lv_err m6cv_store_publish(lv_store *s, uint32_t area, const char *ns, const char *name,
                          const void *data, size_t len, uint32_t required,
                          lv_store_write_result *out, lv_diag *diag);
/* Parse LVMPS-TS header (independent little-endian decode) -> gen/snapshot hash. */
int m6cv_ts_parse(const uint8_t *bytes, size_t len, uint64_t *gen, uint64_t *hash);

#endif /* M6CV_BOOTFX_H */
